#!/usr/bin/env python3
"""замеры этапа 2: отдельная точка, полная серия и перестроение отчёта"""

from __future__ import annotations

import argparse
from contextlib import contextmanager
import csv
from datetime import datetime
import fcntl
import hashlib
import json
import math
import os
from pathlib import Path
import platform
import resource
import shutil
import socket
import statistics
import subprocess
import time

CPP = Path(__file__).resolve().parent
RESULTS = CPP.parent / "results" / "stage2"
FIELDS = ("rate", "measured", "p50_ms", "p99_ms", "max_ms", "late_pct",
          "partial_pct", "answered_pct", "wrong", "orphans", "limit",
          "requests_per_search", "threads", "rss_mb")
INTEGERS = {"rate", "measured", "wrong", "orphans", "limit", "threads", "rss_mb"}


def now():
    return datetime.now().astimezone().isoformat(timespec="seconds")


def digest(path):
    result = hashlib.sha256()
    with Path(path).open("rb") as stream:
        for block in iter(lambda: stream.read(1024 * 1024), b""):
            result.update(block)
    return result.hexdigest()


def write_json(path, value):
    path = Path(path)
    path.parent.mkdir(parents=True, exist_ok=True)
    temporary = path.with_suffix(path.suffix + ".tmp")
    temporary.write_text(json.dumps(value, ensure_ascii=False, indent=2) + "\n")
    temporary.replace(path)


def write_csv(path, rows):
    if not rows:
        return
    with Path(path).open("w", newline="") as stream:
        writer = csv.DictWriter(stream, fieldnames=list(rows[0]))
        writer.writeheader()
        writer.writerows(rows)


def parse_result(text):
    rows = [line.split() for line in text.splitlines()
            if len(line.split()) == 15 and line.split()[-1] in ("HOLDS", "fails")]
    if len(rows) != 1:
        raise ValueError("ожидалась ровно одна строка результата harness")
    row = rows[0]
    result = {key: (int(value) if key in INTEGERS else float(value))
              for key, value in zip(FIELDS, row[:-1])}
    if any(not math.isfinite(value) or value < 0 for value in result.values()):
        raise ValueError("некорректное значение в результате harness")
    result["result"] = row[-1]
    return result


def failure_reasons(result):
    reasons = []
    for key in ("wrong", "orphans", "limit"):
        if result[key]:
            reasons.append(f"{key}={result[key]}")
    if result["p99_ms"] > 300:
        reasons.append(f"p99={result['p99_ms']:.1f} мс > 300")
    if result["late_pct"] > 1:
        reasons.append(f"late={result['late_pct']:.2f}% > 1%")
    if result["answered_pct"] < 98:
        reasons.append(f"answered={result['answered_pct']:.2f}% < 98%")
    if result["result"] == "fails" and not reasons:
        reasons.append("граница HOLDS нарушена до округления вывода harness")
    return reasons


def configurations(pools):
    return [(f"blocking-p{pool}", "blocking", pool) for pool in pools] + [("coro", "coro", 0)]


def expected_counts(rate, warmup, seconds):
    # harness использует целое число наносекунд на период, а не точное 1/rate
    period = int(1e9 / rate)
    total = (int((warmup + seconds) * 1e9) + period - 1) // period
    warm = (int(warmup * 1e9) + period - 1) // period
    return total, total - warm


def rate_grid(start, maximum, step):
    rates = []
    rate = start
    while rate <= maximum:
        rates.append(rate)
        rate = rate + step if step is not None else rate * 2
    return rates


def machine():
    model = next((line.split(":", 1)[1].strip()
                  for line in Path("/proc/cpuinfo").read_text().splitlines()
                  if line.startswith("model name")), platform.processor())
    governor = Path("/sys/devices/system/cpu/cpu0/cpufreq/scaling_governor")
    return {"cpu": model, "cpus": int(subprocess.check_output(["nproc"], text=True)),
            "affinity": sorted(os.sched_getaffinity(0)), "platform": platform.platform(),
            "host": platform.node(), "governor": governor.read_text().strip() if governor.exists() else None}


def source_paths():
    return sorted(list((CPP / "src").glob("*.cpp")) + list((CPP / "src").glob("*.hpp"))
                  + [CPP / "tools/mock.cpp", CPP / "build.sh"])


def load_limits(path):
    return {parts[0]: int(parts[1]) for line in Path(path).read_text().splitlines()
            if (parts := line.split()) and not parts[0].startswith("#")}


def thread_cpu(pid):
    result = {}
    for path in Path(f"/proc/{pid}/task").glob("*/stat"):
        try:
            fields = path.read_text().rsplit(") ", 1)[1].split()
            result[int(path.parent.name)] = int(fields[11]) + int(fields[12])
        except FileNotFoundError:
            pass
    return time.monotonic(), result


def observer_summary(samples, warmup, seconds, period):
    first = next((i for i, sample in enumerate(samples) if sample["requests"] > 0), None)
    if first is None or first == 0:
        raise ValueError("не найден старт запросов в статистике мока")
    # первый price появился между двумя опросами; срез отступает от границ окна
    anchor = (samples[first - 1]["t"] + samples[first]["t"]) / 2
    start, end = anchor + warmup + 2 * period, anchor + warmup + seconds - 2 * period
    if end <= start:
        raise ValueError("слишком короткое окно наблюдения")
    selected = [s for s in samples if start <= s["t"] <= end]
    if len(selected) < 3:
        raise ValueError("слишком мало наблюдений мока")
    duration = selected[-1]["t"] - selected[0]["t"]
    area = sum((b["t"] - a["t"]) * (a["inFlightNow"] + b["inFlightNow"]) / 2
               for a, b in zip(selected, selected[1:]))
    arrivals = selected[-1]["requests"] - selected[0]["requests"]
    if arrivals <= 0 or duration <= 0:
        raise ValueError("пустой поток запросов в окне наблюдения")
    return {"window_seconds": duration, "anchor_uncertainty_ms":
            (samples[first]["t"] - samples[first - 1]["t"]) * 1000,
            "mean_in_flight": area / duration,
            "observed_peak_in_flight": max(s["inFlightNow"] for s in selected),
            "price_rate": arrivals / duration, "mean_remote_ms": area / arrivals * 1000}


@contextmanager
def runner_lock():
    RESULTS.mkdir(parents=True, exist_ok=True)
    with (RESULTS / ".runner.lock").open("a") as lock:
        try:
            fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
        except BlockingIOError:
            raise RuntimeError("другая серия этапа 2 уже выполняется")
        yield


class Series:
    def __init__(self, args):
        self.args = args
        self.root = RESULTS / args.series
        self.path = self.root / "manifest.json"
        if args.command == "plot":
            self.manifest = json.loads(self.path.read_text())
            self.verify_snapshots()
            return
        parameters = {key: getattr(args, key) for key in
                      ("start_rate", "step", "max_rate", "pools", "warmup", "seconds", "repeats", "connections", "sample_period")}
        parameters["rates"] = args.rates or rate_grid(args.start_rate, args.max_rate, args.step)
        sources = {str(p.relative_to(CPP)): digest(p) for p in source_paths()}
        data = args.data.resolve()
        inputs = {name: digest(data / name) for name in ("schedule.bin", "searches.txt", "airlines.conf")}
        identity = {"parameters": parameters, "sources": sources, "inputs": inputs, "machine": machine()}
        if self.path.exists():
            self.manifest = json.loads(self.path.read_text())
            if self.manifest["status"].startswith("invalid"):
                raise ValueError("эта серия помечена как несопоставимая; выбери новое имя серии")
            for key, value in identity.items():
                if self.manifest[key] != value:
                    raise ValueError(f"изменились {key}; выбери новое имя серии")
            self.verify_snapshots()
        else:
            self.root.mkdir(parents=True, exist_ok=True)
            self.manifest = {**identity, "created_at": now(), "status": "preparing", "data": str(data),
                             "git_head": subprocess.check_output(["git", "rev-parse", "HEAD"], cwd=CPP, text=True).strip(),
                             "git_diff": subprocess.check_output(["git", "diff", "--stat"], cwd=CPP, text=True),
                             "compiler": subprocess.check_output([os.environ.get("CXX", "g++"), "--version"], text=True).splitlines()[0],
                             "flags": "-O2 -std=c++20 -pthread -Wall",
                             "mock_threads": max(2, parameters_cpu_count() // 4),
                             "classification": f"HOLDS только если каждый из {args.repeats} прогонов имеет HOLDS; медианы служат для графиков"}
            with (self.root / "build.txt").open("w") as log:
                subprocess.run([str(CPP / "build.sh")], stdout=log, stderr=subprocess.STDOUT, check=True)
                subprocess.run([os.environ.get("CXX", "g++"), "-O2", "-std=c++20", "-pthread", "-Wall",
                                str(CPP / "tools/mock.cpp"), "-o", str(CPP / "out/mock")], stdout=log, stderr=subprocess.STDOUT, check=True)
            for relative in sources:
                target = self.root / "source" / relative
                target.parent.mkdir(parents=True, exist_ok=True)
                shutil.copy2(CPP / relative, target)
            for name in ("searches.txt", "airlines.conf"):
                target = self.root / "inputs" / name
                target.parent.mkdir(parents=True, exist_ok=True)
                shutil.copy2(data / name, target)
            if not (self.root / "inputs/schedule.bin").exists():
                (self.root / "inputs/schedule.bin").symlink_to(data / "schedule.bin")
            (self.root / "bin").mkdir(exist_ok=True)
            self.manifest["binaries"] = {}
            for name in ("harness", "mock"):
                shutil.copy2(CPP / "out" / name, self.root / "bin" / name)
                self.manifest["binaries"][name] = digest(self.root / "bin" / name)
            write_json(self.path, self.manifest)
        self.manifest["status"] = "running"
        write_json(self.path, self.manifest)
        for name in ("bench_stage2.py", "stage2_report.py"):
            shutil.copy2(CPP / name, self.root / "source" / name)

    def verify_snapshots(self):
        for group, folder in (("sources", "source"), ("binaries", "bin"), ("inputs", "inputs")):
            for name, expected in self.manifest[group].items():
                if digest(self.root / folder / name) != expected:
                    raise ValueError(f"изменён снимок {folder}/{name}")

    def log(self, message):
        line = f"{now()} {message}"
        print(line, flush=True)
        with (self.root / "progress.log").open("a") as stream:
            stream.write(line + "\n")

    def folder(self, label, rate, repeat, diagnostic=False):
        root = self.root / "diagnostics" if diagnostic else self.root
        return root / label / f"rate-{rate}" / f"run-{repeat:02}"

    def read_sample(self, folder):
        path = folder / "metadata.json"
        if not path.exists():
            return None
        sample = json.loads(path.read_text())
        if sample["status"] != "complete":
            return None
        for name, expected in sample["files"].items():
            if digest(folder / name) != expected:
                raise ValueError(f"повреждён результат {folder / name}")
        if parse_result((folder / "stdout.txt").read_text()) != sample["metrics"]:
            raise ValueError(f"не совпали метрики {folder}")
        if digest(Path(sample["data"]) / "airlines.conf") != sample["airlines_sha256"]:
            raise ValueError(f"изменён конфиг мока для {folder}")
        return sample

    def run_sample(self, label, impl, pool, rate, repeat, diagnostic=False):
        folder = self.folder(label, rate, repeat, diagnostic)
        existing = self.read_sample(folder)
        if existing:
            self.log(f"готово: {label}, {rate}/с, прогон {repeat}")
            return existing
        if folder.exists():
            attempt = 1
            while folder.with_name(folder.name + f".attempt-{attempt}").exists():
                attempt += 1
            folder.rename(folder.with_name(folder.name + f".attempt-{attempt}"))
        folder.mkdir(parents=True)
        parameters = self.manifest["parameters"]
        data = self.root / ("diagnostics/inputs-double-limits" if diagnostic else "inputs")
        with socket.socket() as reservation:
            reservation.bind(("127.0.0.1", 0))
            port = reservation.getsockname()[1]
        mock_cmd = [str(self.root / "bin/mock"), "--schedule", str(data / "schedule.bin"),
                    "--airlines", str(data / "airlines.conf"), "--port", str(port),
                    "--threads", str(self.manifest["mock_threads"])]
        cmd = [str(self.root / "bin/harness"), "--data", str(data), "--impl", impl, "--rate", str(rate),
               "--seconds", str(parameters["seconds"]), "--warmup", str(parameters["warmup"]),
               "--connections", str(parameters["connections"]), "--port", str(port), "--opt", "retries=2"]
        if pool:
            cmd += ["--opt", f"pool={pool}"]
        write_json(folder / "command.json", {"mock": mock_cmd, "harness": cmd})
        self.log(f"запуск: {label}, {rate}/с, прогон {repeat}/{parameters['repeats']}")
        started = now()
        machine_start = machine()
        if machine_start != self.manifest["machine"]:
            raise ValueError("изменились условия машины перед прогоном; нужна новая серия")
        load_start = os.getloadavg()
        with (folder / "mock.txt").open("w") as log:
            mock = subprocess.Popen(mock_cmd, stdout=log, stderr=subprocess.STDOUT)
            connection = None
            process = None
            try:
                ready_until = time.monotonic() + 30
                while connection is None:
                    if mock.poll() is not None:
                        raise RuntimeError("мок завершился: " + (folder / "mock.txt").read_text())
                    try:
                        connection = socket.create_connection(("127.0.0.1", port), timeout=1)
                    except OSError:
                        if time.monotonic() > ready_until:
                            raise RuntimeError("не дождались запуска мока")
                        time.sleep(0.1)
                reader = connection.makefile("rb")

                def stats():
                    connection.sendall(b"STATS\n")
                    value = json.loads(reader.readline())
                    value["t"] = time.monotonic()
                    value["governor"] = machine_start["governor"]
                    governor = Path("/sys/devices/system/cpu/cpu0/cpufreq/scaling_governor")
                    if governor.exists():
                        value["governor"] = governor.read_text().strip()
                    return value

                samples = [stats()]
                before_cpu = resource.getrusage(resource.RUSAGE_CHILDREN)
                wall_start = time.monotonic()
                first_price = None
                cpu_start = cpu_end = None
                with (folder / "stdout.txt").open("w") as stdout, (folder / "stderr.txt").open("w") as stderr:
                    process = subprocess.Popen(cmd, stdout=stdout, stderr=stderr)
                    deadline = wall_start + parameters["warmup"] + parameters["seconds"] + 30
                    while process.poll() is None:
                        tick = time.monotonic()
                        samples.append(stats())
                        if samples[-1]["requests"] and first_price is None:
                            first_price = samples[-1]["t"]
                        if first_price is not None:
                            elapsed = samples[-1]["t"] - first_price
                            if cpu_start is None and elapsed >= parameters["warmup"] + 0.1:
                                cpu_start = thread_cpu(process.pid)
                            if cpu_end is None and elapsed >= parameters["warmup"] + parameters["seconds"] - 0.1:
                                cpu_end = thread_cpu(process.pid)
                        if tick > deadline:
                            raise TimeoutError("harness не завершился вовремя")
                        time.sleep(max(0, parameters["sample_period"] - (time.monotonic() - tick)))
                wall = time.monotonic() - wall_start
                after_cpu = resource.getrusage(resource.RUSAGE_CHILDREN)
                if process.returncode:
                    raise RuntimeError(f"harness завершился с кодом {process.returncode}")
                final = stats()
                samples.append(final)
                write_json(folder / "mock-stats.json", final)
                with (folder / "observations.jsonl").open("w") as observations:
                    for sample in samples:
                        observations.write(json.dumps(sample, separators=(",", ":")) + "\n")
                metrics = parse_result((folder / "stdout.txt").read_text())
                machine_end = machine()
                if machine_end != machine_start or any(s["governor"] != machine_start["governor"] for s in samples):
                    raise ValueError("режим CPU изменился во время прогона; сырые данные сохранены, нужна новая серия")
                total_count, measured_count = expected_counts(rate, parameters["warmup"], parameters["seconds"])
                if metrics["rate"] != rate or metrics["measured"] != measured_count:
                    raise ValueError("не совпало число измеренных поисков")
                if any(metrics[k] for k in ("wrong", "orphans", "limit")):
                    raise ValueError("ошибка корректности, отмены или лимитов; серия остановлена")
                limits = load_limits(data / "airlines.conf")
                if (final["inFlightNow"] or final["badLines"] or final["limit"]
                        or any(value > limits[airline] for airline, value in final["maxInFlight"].items())):
                    raise ValueError("мок обнаружил незавершённые запросы или нарушение протокола")
                if final["searchesDone"] != total_count:
                    raise ValueError("не все поиски завершились, включая прогрев")
                observation = observer_summary(samples, parameters["warmup"], parameters["seconds"], parameters["sample_period"])
                observation.update({"process_cpu_seconds": after_cpu.ru_utime + after_cpu.ru_stime - before_cpu.ru_utime - before_cpu.ru_stime,
                                    "process_wall_seconds": wall})
                observation["cpu_cores_average"] = observation["process_cpu_seconds"] / wall
                observation["warmup_orphans"] = final["orphans"] - metrics["orphans"]
                observation["coordinator_cores"] = None
                if cpu_start is not None and cpu_end is not None:
                    duration = cpu_end[0] - cpu_start[0]
                    tids = sorted(cpu_start[1].keys() & cpu_end[1].keys())
                    # координатор создаётся после клиентских потоков и перед sampler стенда
                    coordinator = tids[-2] if len(tids) == pool + 12 else None
                    cpu_rows = [{"tid": tid, "role": "coordinator" if tid == coordinator else "other",
                                 "cpu_cores": (cpu_end[1][tid] - cpu_start[1][tid]) / os.sysconf("SC_CLK_TCK") / duration,
                                 "window_seconds": duration} for tid in tids]
                    write_csv(folder / "thread-cpu.csv", cpu_rows)
                    if coordinator is not None:
                        observation["coordinator_cores"] = next(r["cpu_cores"] for r in cpu_rows if r["tid"] == coordinator)
                sample = {"status": "complete", "label": label, "impl": impl, "pool": pool,
                          "rate": rate, "repeat": repeat, "started_at": started, "finished_at": now(),
                          "data": str(data), "airlines_sha256": digest(data / "airlines.conf"),
                          "machine_start": machine_start, "machine_end": machine_end,
                          "loadavg_start": load_start, "loadavg_end": os.getloadavg(),
                          "metrics": metrics, "observation": observation, "failure_reasons": failure_reasons(metrics),
                          "files": {name: digest(folder / name) for name in
                                    ("stdout.txt", "stderr.txt", "command.json", "mock-stats.json", "observations.jsonl", "thread-cpu.csv")
                                    if (folder / name).exists()}}
                write_json(folder / "metadata.json", sample)
                self.log(f"{label}, {rate}/с: {metrics['result']}, p99={metrics['p99_ms']:.1f} мс, answered={metrics['answered_pct']:.2f}%")
                return sample
            finally:
                if process is not None and process.poll() is None:
                    process.terminate()
                    try:
                        process.wait(timeout=5)
                    except subprocess.TimeoutExpired:
                        process.kill()
                        process.wait()
                if connection is not None:
                    connection.close()
                mock.terminate()
                try:
                    mock.wait(timeout=5)
                except subprocess.TimeoutExpired:
                    mock.kill()
                    mock.wait()

    def point(self, label, impl, pool, rate, diagnostic=False):
        return [self.run_sample(label, impl, pool, rate, repeat, diagnostic)
                for repeat in range(1, self.manifest["parameters"]["repeats"] + 1)]

    def collected(self, diagnostic=False):
        base = self.root / "diagnostics" if diagnostic else self.root
        return [self.read_sample(p.parent) for p in sorted(base.glob("*/rate-*/run-*/metadata.json"))
                if ".attempt-" not in str(p)]

    def tables(self):
        samples = [sample for sample in self.collected() if sample]
        rows = [{"configuration": s["label"], "repeat": s["repeat"], "pool": s["pool"], **s["metrics"],
                 **s["observation"], "failure_reasons": "; ".join(s["failure_reasons"])} for s in samples]
        write_csv(self.root / "samples.csv", rows)
        summary = []
        for label, rate in sorted({(s["label"], s["rate"]) for s in samples}):
            group = [s for s in samples if s["label"] == label and s["rate"] == rate]
            if len(group) != self.manifest["parameters"]["repeats"]:
                continue
            row = {"configuration": label, "pool": group[0]["pool"], "rate": rate,
                   "runs": len(group), "holds_runs": sum(s["metrics"]["result"] == "HOLDS" for s in group)}
            row["result"] = "HOLDS" if row["holds_runs"] == len(group) else "fails"
            for key in ("p99_ms", "answered_pct", "late_pct", "partial_pct", "threads", "rss_mb", "requests_per_search"):
                values = [s["metrics"][key] for s in group]
                row[key] = statistics.median(values)
                row[key + "_min"], row[key + "_max"] = min(values), max(values)
            for key in ("wrong", "orphans", "limit"):
                row[key] = sum(s["metrics"][key] for s in group)
            for key in ("mean_in_flight", "price_rate", "mean_remote_ms", "observed_peak_in_flight", "cpu_cores_average", "coordinator_cores"):
                values = [s["observation"].get(key) for s in group if s["observation"].get(key) is not None]
                row[key] = statistics.median(values) if values else None
            row["cpu_observed_runs"] = sum(s["observation"]["cpu_cores_average"] is not None for s in group)
            row["warmup_orphans"] = sum(s["observation"].get("warmup_orphans", 0) for s in group)
            row["failure_reasons"] = "; ".join(sorted({reason for s in group for reason in s["failure_reasons"]}))
            summary.append(row)
        write_csv(self.root / "benchmarks.csv", summary)
        return summary

    def diagnostic(self, rate):
        data = self.root / "diagnostics/inputs-double-limits"
        data.mkdir(parents=True, exist_ok=True)
        lines = []
        for line in (self.root / "inputs/airlines.conf").read_text().splitlines():
            parts = line.split()
            if parts and not parts[0].startswith("#"):
                parts[1] = str(2 * int(parts[1]))
                line = " ".join(parts)
            lines.append(line)
        (data / "airlines.conf").write_text("\n".join(lines) + "\n")
        for name in ("schedule.bin", "searches.txt"):
            path = data / name
            if not path.exists():
                path.symlink_to(os.path.relpath(self.root / "inputs" / name, data))
        self.point("coro-double-limits", "coro", 0, rate, diagnostic=True)

    def full(self):
        parameters = self.manifest["parameters"]
        active = configurations(parameters["pools"])
        first_fail = {}
        for rate in parameters["rates"]:
            # чередуем конфигурации между повторами, чтобы уменьшить влияние времени запуска
            for repeat in range(1, parameters["repeats"] + 1):
                for label, impl, pool in active:
                    self.run_sample(label, impl, pool, rate, repeat)
            summary = self.tables()
            for label, impl, pool in active[:]:
                row = next(r for r in summary if r["configuration"] == label and r["rate"] == rate)
                if rate == parameters["start_rate"] and row["result"] != "HOLDS":
                    raise ValueError("общая стартовая частота не держится; нужна новая серия с меньшим start-rate")
                if row["result"] == "fails":
                    first_fail[label] = rate
                    active.remove((label, impl, pool))
                    self.log(f"первая точка fails для {label}: {rate}/с; {row['failure_reasons']}")
            if not active:
                break
        if active:
            raise ValueError("не достигнут первый fails; расширь rates или max-rate в новой серии")
        self.diagnostic(first_fail["coro"])
        self.manifest.update({"status": "measured", "first_fail": first_fail, "finished_at": now()})
        write_json(self.path, self.manifest)
        self.plot()

    def plot(self):
        self.verify_snapshots()
        rows = self.tables()
        parameters = self.manifest["parameters"]
        for label, _, _ in configurations(parameters["pools"]):
            points = sorted([r for r in rows if r["configuration"] == label], key=lambda r: r["rate"])
            if not points or points[0]["result"] != "HOLDS" or points[-1]["result"] != "fails":
                raise ValueError(f"нет полной развёртки для {label}")
            expected = [rate for rate in parameters["rates"] if rate <= points[-1]["rate"]]
            if [r["rate"] for r in points] != expected or any(r["result"] != "HOLDS" for r in points[:-1]):
                raise ValueError(f"неполная сетка до первого fails: {label}")
        diagnostics = self.collected(diagnostic=True)
        if len(diagnostics) != parameters["repeats"]:
            raise ValueError("нет диагностических прогонов с удвоенными лимитами")
        analysis = ("bench_stage2.py", "stage2_report.py", "tools/check_stage2_runner.py", "tools/check_stage2_results.py")
        for name in analysis:
            target = self.root / "source" / name
            target.parent.mkdir(parents=True, exist_ok=True)
            shutil.copy2(CPP / name, target)
        self.manifest["analysis_sources"] = {name: digest(self.root / "source" / name) for name in analysis}
        from stage2_report import generate
        generate(self.root, self.manifest, rows, self.collected(), diagnostics)
        plots = json.loads((self.root / "plots/index.json").read_text())
        write_json(self.root / "validation.json", {"status": "passed", "checked_at": now(),
                   "configurations": len(configurations(parameters["pools"])), "points": len(rows),
                   "runs": sum(r["runs"] for r in rows), "diagnostic_runs": len(diagnostics),
                   "common_start_holds": True, "all_measured_answers_checked_by_harness": True,
                   "wrong": sum(r["wrong"] for r in rows), "orphans": sum(r["orphans"] for r in rows),
                   "limit": sum(r["limit"] for r in rows), "first_fail": self.manifest["first_fail"],
                   "warmup_orphans": sum(r["warmup_orphans"] for r in rows),
                   "plots": [p["png"] for p in plots], "source_and_input_hashes_verified": True})
        self.manifest["status"] = "complete"
        write_json(self.path, self.manifest)
        self.log("серия завершена: README.md, benchmarks.csv, графики и validation.json")


def parameters_cpu_count():
    return os.cpu_count() or 2


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    sub = parser.add_subparsers(dest="command", required=True)
    for command in ("full", "run", "plot"):
        child = sub.add_parser(command)
        child.add_argument("--series", default="run-001")
        if command == "plot":
            continue
        child.add_argument("--data", type=Path, default=CPP.parent / "data")
        child.add_argument("--start-rate", type=int, default=25)
        child.add_argument("--step", type=int, help="линейный шаг вместо удвоения частоты")
        child.add_argument("--max-rate", type=int, default=3200)
        child.add_argument("--rates", type=int, nargs="+", help="явная возрастающая сетка частот")
        child.add_argument("--pools", type=int, nargs=2, default=[200, 400])
        child.add_argument("--warmup", type=float, default=5)
        child.add_argument("--seconds", type=float, default=20)
        child.add_argument("--repeats", type=int, default=3)
        child.add_argument("--connections", type=int, default=8)
        child.add_argument("--sample-period", type=float, default=0.05)
        if command == "run":
            child.add_argument("--impl", choices=["blocking", "coro"], required=True)
            child.add_argument("--pool", type=int, default=200)
            child.add_argument("--rate", type=int, required=True)
    args = parser.parse_args()
    if not args.series or Path(args.series).name != args.series or args.series in (".", ".."):
        parser.error("series должен быть именем одного каталога")
    if args.command != "plot":
        if args.rates and (args.rates != sorted(set(args.rates)) or args.rates[0] != args.start_rate):
            parser.error("rates должны возрастать без повторов и начинаться с start-rate")
        if (min(args.start_rate, args.max_rate, args.seconds, args.repeats, args.connections, *args.pools) <= 0
                or (args.step is not None and args.step <= 0)
                or args.warmup < 0 or args.pools[1] != 2 * args.pools[0]
                or args.sample_period <= 0 or args.seconds < 8 * args.sample_period or args.max_rate < args.start_rate):
            parser.error("некорректные параметры; второй пул должен быть вдвое больше первого")
        if args.command == "run" and (args.rate <= 0 or args.pool <= 0):
            parser.error("rate и pool должны быть положительными")
    with runner_lock():
        series = Series(args)
        if args.command == "full":
            series.full()
        elif args.command == "plot":
            series.plot()
        else:
            label = f"blocking-p{args.pool}" if args.impl == "blocking" else "coro"
            series.point(label, args.impl, args.pool if args.impl == "blocking" else 0, args.rate)
            series.tables()


if __name__ == "__main__":
    main()
