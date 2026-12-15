import argparse
import csv
from collections import defaultdict
from pathlib import Path

import matplotlib

matplotlib.use("Agg")
import matplotlib.pyplot as plt


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("inputs", nargs="+", type=Path)
    parser.add_argument("--output", required=True, type=Path)
    args = parser.parse_args()

    series = defaultdict(list)
    for path in args.inputs:
        with path.open(newline="") as source:
            for row in csv.DictReader(source):
                if row["mode"] != "full":
                    raise ValueError(f"{path}: expected full measurements")
                series[row["collector"]].append(
                    (int(row["threads"]), float(row["median_ops_per_second"]) / 1e6)
                )

    labels = {
        "baseline": "Однопоточная база",
        "empty-lock": "Пустой лок",
        "mutex": "Общий мьютекс",
        "sharded": "16 групп мьютексов",
        "tls": "Локальные данные потоков",
        "double-buffer": "Двойная буферизация",
    }
    fig, axes = plt.subplots(1, 2, figsize=(12, 4), layout="constrained")
    for name, points in series.items():
        threads, speeds = zip(*sorted(points))
        label = labels.get(name, name)
        line, = axes[0].plot(threads, speeds, marker="o", label=label)
        if name in ("empty-lock", "mutex", "sharded"):
            axes[1].plot(threads, speeds, marker="o", label=label, color=line.get_color())

    axes[0].set_title("Все реализации")
    axes[1].set_title("Мьютексы при каждой записи")
    for axis in axes:
        axis.set_xlabel("Число потоков")
        axis.set_ylabel("Млн операций в секунду")
        axis.set_xticks([1, 2, 4, 8, 16])
        axis.set_ylim(bottom=0)
        axis.grid(alpha=0.3)
    axes[0].legend(loc="upper left", fontsize=8)
    axes[1].legend()
    fig.suptitle("Коллектор метрик: медианы пяти замеров по 5 секунд")
    args.output.parent.mkdir(parents=True, exist_ok=True)
    fig.savefig(args.output, dpi=180)
    plt.close(fig)


if __name__ == "__main__":
    main()
