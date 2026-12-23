#!/usr/bin/env python3
"""сверка окончательной серии с исходными журналами и требованиями задания"""

import argparse
import csv
import hashlib
import json
import math
from pathlib import Path
import statistics
import struct
import sys

CPP = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(CPP))
from bench_stage2 import observer_summary, parse_result


def load(path):
    return json.loads(path.read_text())


def sha(path):
    value = hashlib.sha256()
    with path.open("rb") as stream:
        for block in iter(lambda: stream.read(1024 * 1024), b""):
            value.update(block)
    return value.hexdigest()


def same(a, b):
    assert math.isclose(float(a), float(b), rel_tol=1e-10, abs_tol=1e-9), (a, b)


def check(root):
    manifest = load(root / "manifest.json")
    parameters = manifest["parameters"]
    assert manifest["status"] == "complete"
    assert parameters["warmup"] >= 5 and parameters["seconds"] >= 20 and parameters["repeats"] >= 3
    assert parameters["pools"][1] == 2 * parameters["pools"][0]
    for group, directory in (("sources", "source"), ("inputs", "inputs"), ("binaries", "bin")):
        for name, expected in manifest[group].items():
            assert sha(root / directory / name) == expected, name
    for name, expected in manifest.get("analysis_sources", {}).items():
        assert sha(root / "source" / name) == expected, name
    with (root / "samples.csv").open() as stream:
        csv_samples = {(r["configuration"], int(r["rate"]), int(r["repeat"])): r for r in csv.DictReader(stream)}
    with (root / "benchmarks.csv").open() as stream:
        rows = list(csv.DictReader(stream))
    native_samples = {}
    for row in rows:
        name, rate = row["configuration"], int(row["rate"])
        group = []
        for repeat in range(1, parameters["repeats"] + 1):
            folder = root / name / f"rate-{rate}" / f"run-{repeat:02}"
            sample = load(folder / "metadata.json")
            assert sample["status"] == "complete"
            assert sample["machine_start"] == sample["machine_end"] == manifest["machine"]
            for filename, expected in sample["files"].items():
                assert sha(folder / filename) == expected, folder / filename
            native = parse_result((folder / "stdout.txt").read_text())
            assert native == sample["metrics"]
            assert all(native[k] == 0 for k in ("wrong", "orphans", "limit"))
            assert native["measured"] > 0
            key = name, rate, repeat
            saved = csv_samples[key]
            for field, value in native.items():
                if field == "result":
                    assert saved[field] == value
                else:
                    same(saved[field], value)
            snapshots = [json.loads(line) for line in (folder / "observations.jsonl").read_text().splitlines()]
            assert all(s["governor"] == manifest["machine"]["governor"] for s in snapshots)
            observation = observer_summary(snapshots, parameters["warmup"], parameters["seconds"], parameters["sample_period"])
            for field, value in observation.items():
                same(sample["observation"][field], value)
                same(saved[field], value)
            stats = load(folder / "mock-stats.json")
            assert stats["inFlightNow"] == stats["limit"] == stats["badLines"] == 0
            assert stats["orphans"] == native["orphans"] + sample["observation"].get("warmup_orphans", 0)
            with (folder / "thread-cpu.csv").open() as stream:
                cpu = list(csv.DictReader(stream))
            assert len(cpu) == sample["pool"] + 12
            coord, = [r for r in cpu if r["role"] == "coordinator"]
            same(coord["cpu_cores"], sample["observation"]["coordinator_cores"])
            native_samples[key] = native
            group.append(sample)
        holds = sum(s["metrics"]["result"] == "HOLDS" for s in group)
        assert int(row["holds_runs"]) == holds
        assert row["result"] == ("HOLDS" if holds == parameters["repeats"] else "fails")
        for field in ("p99_ms", "answered_pct", "late_pct", "partial_pct", "threads", "rss_mb", "requests_per_search"):
            values = [s["metrics"][field] for s in group]
            same(row[field], statistics.median(values))
            same(row[field + "_min"], min(values))
            same(row[field + "_max"], max(values))
        for field in ("mean_in_flight", "price_rate", "mean_remote_ms", "observed_peak_in_flight", "cpu_cores_average", "coordinator_cores"):
            same(row[field], statistics.median(s["observation"][field] for s in group if s["observation"][field] is not None))
    assert len(csv_samples) == len(native_samples)
    names = {row["configuration"] for row in rows}
    assert names == {"coro", *(f"blocking-p{p}" for p in parameters["pools"])}
    for name in names:
        points = sorted([r for r in rows if r["configuration"] == name], key=lambda r: int(r["rate"]))
        assert all(r["result"] == "HOLDS" for r in points[:-1]) and points[-1]["result"] == "fails"
        assert int(points[0]["rate"]) == parameters["start_rate"]
        assert int(points[-1]["rate"]) == manifest["first_fail"][name]
        assert [int(r["rate"]) for r in points] == [r for r in parameters["rates"] if r <= int(points[-1]["rate"])]
    with (root / "little-law.csv").open() as stream:
        for row in csv.DictReader(stream):
            same(float(row["mean_in_flight"]) / float(row["baseline_rate"]), row["remote_seconds_per_search"])
            if row["estimated_pool_rate"]:
                pool = int(row["configuration"].removeprefix("blocking-p"))
                same(pool / float(row["remote_seconds_per_search"]), row["estimated_pool_rate"])
    plotted = load(root / "plots/data.json")
    assert len(plotted) == len(rows)
    for actual, expected in zip(plotted, rows):
        for field, value in actual.items():
            if value is None:
                assert expected[field] == ""
            elif isinstance(value, (float, int)):
                same(value, expected[field])
            else:
                assert value == expected[field]
    figures = load(root / "plots/index.json")
    assert {Path(f["png"]).stem for f in figures} == {"p99", "answered", "blocking-pools", "capacity"}
    report = (root / "README.md").read_text()
    for figure in figures:
        assert figure["caption"] in report
        for extension, expected in figure["sha256"].items():
            path = root / "plots" / (Path(figure["png"]).stem + extension)
            assert sha(path) == expected
        png = (root / figure["png"]).read_bytes()
        assert png[:8] == b'\x89PNG\r\n\x1a\n'
        width, height = struct.unpack('>II', png[16:24])
        assert width >= 1000 and height >= 500
    diagnostics = list((root / "diagnostics/coro-double-limits").glob("rate-*/run-*/metadata.json"))
    assert len(diagnostics) == parameters["repeats"]
    for path in diagnostics:
        sample = load(path)
        assert sample["rate"] == manifest["first_fail"]["coro"]
        assert all(sample["metrics"][key] == 0 for key in ("wrong", "orphans", "limit"))
    result = {"status": "passed", "points": len(rows), "native_runs": len(native_samples),
              "diagnostic_runs": len(diagnostics), "figures": len(figures),
              "raw_output_matches_csv": True, "medians_and_ranges_recomputed": True,
              "little_law_recomputed": True, "observations_recomputed": True,
              "source_and_input_hashes_verified": True, "plot_data_and_hashes_verified": True,
              "common_start_and_first_fails_verified": True}
    (root / "audit.json").write_text(json.dumps(result, ensure_ascii=False, indent=2) + "\n")
    print(json.dumps(result, ensure_ascii=False, indent=2))


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("series", type=Path)
    check(parser.parse_args().series.resolve())
