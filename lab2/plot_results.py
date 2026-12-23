#!/usr/bin/env python3
"""перестроение графиков отчёта из сохранённых csv без новых измерений"""

import csv
import os
from pathlib import Path

ROOT = Path(__file__).resolve().parent
RESULTS = ROOT / "results"
PLOTS = RESULTS / "plots"
CACHE = ROOT / "student-cpp" / "build" / "matplotlib"
CACHE.mkdir(parents=True, exist_ok=True)
os.environ.setdefault("MPLCONFIGDIR", str(CACHE))

import matplotlib

matplotlib.use("Agg")
import matplotlib.pyplot as plt
from matplotlib.ticker import MaxNLocator

BLUE = "#2563eb"
RED = "#dc2626"
ORANGE = "#d97706"
plt.rcParams.update({
    "font.family": "DejaVu Sans",
    "font.size": 11,
    "axes.spines.top": False,
    "axes.spines.right": False,
    "axes.axisbelow": True,
    "svg.fonttype": "none",
    "svg.hashsalt": "lab2-report",
})


def read_csv(name):
    with (RESULTS / name).open(newline="") as stream:
        return list(csv.DictReader(stream))


def save(fig, name):
    fig.tight_layout()
    fig.savefig(PLOTS / f"{name}.png", dpi=180, bbox_inches="tight")
    fig.savefig(PLOTS / f"{name}.svg", bbox_inches="tight", metadata={"Date": None})
    plt.close(fig)


def plot_stress():
    rows = read_csv("stress.csv")
    cases = [("V1", "none"), ("V1", "yield"), ("V2", "none")]
    fig, ax = plt.subplots(figsize=(7.5, 4.5))
    for repeat, color, offset in [(1, BLUE, -0.12), (2, ORANGE, 0), (3, "#059669", 0.12)]:
        values = [float(next(row["percent"] for row in rows
                             if (row["version"], row["window"]) == case
                             and int(row["repeat"]) == repeat)) for case in cases]
        ax.scatter([index + offset for index in range(len(cases))], values,
                   s=65, color=color, label=f"Прогон {repeat}", zorder=3)
    ax.set_xticks(range(len(cases)), ["V1 · none", "V1 · yield", "V2 · none"])
    ax.set_ylim(-3, 106)
    ax.set_ylabel("Овердрафты, %")
    ax.set_title("Стресс-тест: 10 000 попыток в каждом прогоне")
    ax.grid(axis="y", alpha=0.25)
    ax.legend(loc="lower center", bbox_to_anchor=(0.5, -0.25), ncol=3, frameon=False)
    save(fig, "stress")


def plot_bounded():
    rows = read_csv("bounded.csv")
    dfs = {row["target"]: int(row["schedules"]) for row in read_csv("dfs.csv")}
    fig, axes = plt.subplots(1, 2, figsize=(11.5, 4.5))
    for ax, target in zip(axes, ["withdraw-v1", "transfer"]):
        selected = sorted((row for row in rows if row["target"] == target),
                          key=lambda row: int(row["bound"]))
        x = [int(row["bound"]) for row in selected]
        failed = [int(row["fail"]) for row in selected]
        passed = [int(row["schedules"]) - int(row["fail"]) for row in selected]
        ax.bar(x, passed, color=BLUE, width=0.55, label="Без ошибки")
        ax.bar(x, failed, bottom=passed, color=RED, width=0.55, label="С ошибкой")
        ax.axhline(dfs[target], color="#475569", linestyle="--", linewidth=1.2,
                   label="Всего в полном DFS")
        for value, row in zip(x, selected):
            ax.text(value, int(row["schedules"]) + 0.15,
                    f'{row["schedules"]} / {row["fail"]}', ha="center", fontsize=10)
        ax.set_xticks(x)
        ax.set_ylim(0, dfs[target] + 2.4)
        ax.yaxis.set_major_locator(MaxNLocator(integer=True))
        ax.set_xlabel("Лимит вытеснений K")
        ax.set_ylabel("Число расписаний")
        ax.set_title(target)
        ax.grid(axis="y", alpha=0.2)
        ax.legend(loc="upper left", fontsize=9, frameon=False)
    save(fig, "bounded")


def plot_collector():
    first = next(row for row in read_csv("collector.csv")
                 if row["target"] == "collector-nostep3-1x1")
    growth = read_csv("collector_growth.csv")
    one_writer = sorted([first] + [row for row in growth if row["strategy"] == "dfs"],
                        key=lambda row: int(row["target"].rsplit("x", 1)[1]))
    two_writers = sorted((row for row in growth if row["strategy"].startswith("bounded")),
                         key=lambda row: int(row["strategy"].split()[1]))
    fig, axes = plt.subplots(1, 2, figsize=(12, 4.7))
    series = [
        (axes[0], one_writer, [int(row["target"].rsplit("x", 1)[1]) for row in one_writer],
         "Один писатель · полный DFS", "Число вызовов record()"),
        (axes[1], two_writers, [int(row["strategy"].split()[1]) for row in two_writers],
         "Два писателя по одной записи · bounded", "Лимит вытеснений K"),
    ]
    for ax, rows, x, title, xlabel in series:
        values = [int(row["schedules"]) for row in rows]
        ax.plot(x, values, "o-", color=BLUE, linewidth=2, markersize=7)
        for position, value in zip(x, values):
            ax.annotate(f"{value:,}".replace(",", " "), (position, value),
                        xytext=(0, 9), textcoords="offset points", ha="center", fontsize=10)
        ax.set_yscale("log")
        ax.set_ylim(min(values) * 0.65, max(values) * 3)
        ax.set_xticks(x)
        ax.set_title(title, fontsize=11)
        ax.set_xlabel(xlabel)
        ax.set_ylabel("Расписаний, логарифмическая шкала")
        ax.grid(axis="y", which="both", alpha=0.18)
    axes[1].scatter([2], [945], marker="*", s=200, color=ORANGE, zorder=4,
                    label="Первые ошибки: K = 2")
    axes[1].legend(loc="upper left", fontsize=9, frameon=False)
    save(fig, "collector_growth")


def plot_batches():
    rows = [row for row in read_csv("ministress.csv")
            if row["label"] in ["batch-small", "batch-large"]]
    rows.sort(key=lambda row: int(row["cells"]))
    values = [float(row["zero_percent"]) for row in rows]
    fig, ax = plt.subplots(figsize=(7.5, 4.7))
    ax.bar(range(len(rows)), values, color=[BLUE, ORANGE], width=0.5)
    labels = [f'{int(row["cells"]):,}\n{int(row["rounds"]):,} раундов'.replace(",", " ")
              for row in rows]
    ax.set_xticks(range(len(rows)), labels)
    for index, value in enumerate(values):
        ax.text(index, value + 0.7, f"{value:.3f}%", ha="center", fontsize=12)
    ax.set_ylim(0, max(1, max(values) * 1.25))
    ax.set_xlabel("Ячеек в пачке")
    ax.set_ylabel("Исход (0, 0), %")
    ax.set_title("Acquire/release: по 20 000 000 наблюдений")
    ax.grid(axis="y", alpha=0.2)
    save(fig, "store_buffering_batches")


def main():
    PLOTS.mkdir(parents=True, exist_ok=True)
    plot_stress()
    plot_bounded()
    plot_collector()
    plot_batches()
    print(f"Сохранены четыре графика в PNG и SVG: {PLOTS}")


if __name__ == "__main__":
    main()
