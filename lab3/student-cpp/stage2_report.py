"""графики и отчёт второго этапа по сохранённой серии"""

import csv
import hashlib
import json
import os
from pathlib import Path
import statistics


LABELS = {"coro": "Корутины Asio"}
COLORS = ["#2166ac", "#e08214", "#1b9e77"]


def label(name):
    return LABELS.get(name, "Блокирующая, пул " + name.removeprefix("blocking-p"))


def write_csv(path, rows):
    with path.open("w", newline="") as stream:
        writer = csv.DictWriter(stream, fieldnames=list(rows[0]))
        writer.writeheader()
        writer.writerows(rows)


def generate(root, manifest, rows, samples, diagnostics):
    os.environ.setdefault("MPLCONFIGDIR", str(root / ".matplotlib"))
    import matplotlib
    matplotlib.use("Agg")
    import matplotlib.pyplot as plt

    parameters = manifest["parameters"]
    names = [f"blocking-p{pool}" for pool in parameters["pools"]] + ["coro"]
    groups = {name: sorted([r for r in rows if r["configuration"] == name], key=lambda r: r["rate"])
              for name in names}
    plots = root / "plots"
    plots.mkdir(exist_ok=True)
    index = []

    def save(fig, name, caption):
        fig.savefig(plots / (name + ".png"), dpi=180)
        fig.savefig(plots / (name + ".svg"))
        plt.close(fig)
        index.append({"png": "plots/" + name + ".png", "svg": "plots/" + name + ".svg",
                      "caption": caption, "sha256": {extension: hashlib.sha256((plots / (name + extension)).read_bytes()).hexdigest()
                                                      for extension in (".png", ".svg")}})

    def lines(axis, key, selected):
        for name in selected:
            points = groups[name]
            xs, ys = [p["rate"] for p in points], [p[key] for p in points]
            color = COLORS[names.index(name)]
            marker = ("s", "^", "o")[names.index(name)]
            low = [p.get(key + "_min", p[key]) for p in points]
            high = [p.get(key + "_max", p[key]) for p in points]
            axis.errorbar(xs, ys, yerr=[[y - a for y, a in zip(ys, low)],
                                      [b - y for y, b in zip(ys, high)]],
                          color=color, marker=marker, markerfacecolor="white", markersize=7,
                          capsize=3, label=label(name))
            failed = points[-1]
            axis.scatter([failed["rate"]], [failed[key]], marker="x", color="#c62828", s=95, zorder=5)
        axis.set_xlabel("Частота, поисков/с")
        axis.grid(alpha=0.25)

    failures_text = "; ".join(f"{label(name)} — {groups[name][-1]['rate']}/с" for name in names)
    p99_caption = (f"Красные кресты отмечают первые точки fails на сетке: {failures_text}. "
                   "Показаны медианы p99 отдельных прогонов и диапазоны min–max; слева полная шкала с дедлайном 300 мс, справа увеличение области значений. "
                   "Начало закрытия на отметке 290 мс удерживает задержку около этой границы, поэтому ухудшение полноты ответа нужно смотреть на следующем графике.")
    delayed = [name for name in names if groups[name][-1]["p99_ms_max"] > 300]
    if delayed:
        p99_caption = (f"Красные кресты отмечают первые точки fails на сетке: {failures_text}. "
                       "Показаны медианы p99 и диапазоны min–max; слева полная шкала с дедлайном, справа увеличение области значений. "
                       "Граница 300 мс нарушена у " + ", ".join(label(name) for name in delayed)
                       + ": обработчик таймера выполняется в очереди координатора и при перегрузке тоже может опоздать.")
    fig, axes = plt.subplots(1, 2, figsize=(12, 4.5), layout="constrained")
    for axis in axes:
        lines(axis, "p99_ms", names)
        axis.set_ylabel("p99, мс")
    axes[0].axhline(300, color="black", linestyle="--", linewidth=1, label="Дедлайн 300 мс")
    axes[0].set_ylim(0, max(315, max(r["p99_ms_max"] for r in rows) * 1.04))
    axes[0].set_title("Полная шкала и дедлайн")
    axes[1].set_ylim(min(r["p99_ms_min"] for r in rows) - 0.3, max(r["p99_ms_max"] for r in rows) + 0.3)
    axes[1].set_title("Увеличенная область значений")
    axes[0].legend(fontsize=8)
    fig.suptitle("Этап 2: задержка ответа при росте частоты")
    save(fig, "p99", p99_caption)

    answered_caption = (f"Пунктир задаёт требование answered ≥ 98%; вертикальные отрезки показывают разброс {parameters['repeats']} прогонов, справа увеличена область около порога. "
                        + "; ".join(f"{label(name)}: на {groups[name][-1]['rate']}/с answered находится в диапазоне "
                                   f"{groups[name][-1]['answered_pct_min']:.2f}–{groups[name][-1]['answered_pct_max']:.2f}%"
                                   for name in names) + ". "
                        "Точка считается HOLDS, только если все прогоны удовлетворяют всем условиям стенда, поэтому крест может стоять и у медианы выше 98%.")
    fig, axes = plt.subplots(1, 2, figsize=(12, 4.5), layout="constrained")
    for axis in axes:
        lines(axis, "answered_pct", names)
        axis.axhline(98, color="black", linestyle="--", linewidth=1, label="Требование 98%")
        axis.set_ylabel("Ответы OK на нужные ключи, %")
    axes[0].set_ylim(max(0, min(r["answered_pct_min"] for r in rows) - 1), 100.2)
    axes[0].set_title("Все измеренные значения")
    axes[1].set_ylim(97, 100.2)
    axes[1].set_title("Область около требования 98%")
    axes[0].legend(fontsize=8)
    fig.suptitle("Этап 2: полнота ответов при росте частоты")
    save(fig, "answered", answered_caption)

    smaller, larger = [groups[name][-1]["rate"] for name in names[:2]]
    pool_caption = (f"При увеличении пула с {parameters['pools'][0]} до {parameters['pools'][1]} первая измеренная точка fails "
                    f"переместилась с {smaller} до {larger} поисков/с: отношение {larger / smaller:.2f}. "
                    "Увеличение пула меняет число одновременно ожидающих get(), но сохраняет лимиты авиакомпаний и дедлайн; "
                    f"поэтому граница HOLDS не обязана вырасти вдвое. Разброс показан по {parameters['repeats']} независимым прогонам.")
    fig, axes = plt.subplots(1, 2, figsize=(12, 4.5), layout="constrained")
    for axis, key, title, threshold in zip(axes, ("p99_ms", "answered_pct"), ("p99, мс", "answered, %"), (300, 98)):
        lines(axis, key, names[:2])
        axis.axhline(threshold, color="black", linestyle="--", linewidth=1)
        axis.set_ylabel(title)
        axis.legend(fontsize=8)
    axes[0].set_ylim(0, max(315, max(r["p99_ms_max"] for r in rows) * 1.04))
    fig.suptitle("Блокирующая версия: влияние размера пула")
    save(fig, "blocking-pools", pool_caption)

    capacity_caption = ("Слева — медиана средних нагрузок трёх прогонов: число запросов, находящихся в работе у мока в установившейся части замера, "
                        "справа — пиковое число потоков всего процесса стенда. "
                        "Внешний счётчик мока не включает очередь агрегатора и передачу результата координатору, "
                        "поэтому его нельзя считать точным числом занятых работников; он используется для оценки по закону Литтла.")
    fig, axes = plt.subplots(1, 2, figsize=(12, 4.5), layout="constrained")
    for axis, key, title in zip(axes, ("mean_in_flight", "threads"), ("Среднее число запросов у мока", "Пиковое число потоков процесса")):
        lines(axis, key, names)
        axis.set_ylabel(title)
        axis.set_ylim(bottom=0)
        axis.legend(fontsize=8)
    for pool, color in zip(parameters["pools"], COLORS):
        axes[0].axhline(pool, color=color, linestyle=":", linewidth=1)
    fig.suptitle("Ожидание запросов и ресурсы процесса")
    save(fig, "capacity", capacity_caption)

    (plots / "index.json").write_text(json.dumps(index, ensure_ascii=False, indent=2) + "\n")
    (plots / "data.json").write_text(json.dumps(rows, ensure_ascii=False, indent=2) + "\n")

    limits = {parts[0]: int(parts[1]) for line in (root / "inputs/airlines.conf").read_text().splitlines()
              if (parts := line.split()) and not parts[0].startswith("#")}
    little = []
    for name in names:
        baseline, failed = groups[name][0], groups[name][-1]
        demand = baseline["mean_in_flight"] / baseline["rate"]
        little.append({"configuration": name, "baseline_rate": baseline["rate"], "mean_in_flight": baseline["mean_in_flight"],
                       "price_rate": baseline["price_rate"], "mean_remote_ms": baseline["mean_remote_ms"],
                       "remote_seconds_per_search": demand,
                       "estimated_pool_rate": baseline["pool"] / demand if baseline["pool"] else "",
                       "last_holds_rate": groups[name][-2]["rate"], "first_fails_rate": failed["rate"],
                       "mean_in_flight_at_fail": failed["mean_in_flight"]})
    write_csv(root / "little-law.csv", little)
    airline_rows = []
    for name in names:
        rate = groups[name][-1]["rate"]
        selected = [s for s in samples if s["label"] == name and s["rate"] == rate]
        stats = [json.loads((root / name / f"rate-{rate}" / f"run-{s['repeat']:02}" / "mock-stats.json").read_text())
                 for s in selected]
        for airline, limit in limits.items():
            peaks = [s["maxInFlight"][airline] for s in stats]
            airline_rows.append({"configuration": name, "rate": rate, "airline": airline, "limit": limit,
                                 "peak_min": min(peaks), "peak_max": max(peaks),
                                 "runs_at_limit": sum(p == limit for p in peaks)})
    write_csv(root / "airline-peaks.csv", airline_rows)

    diagnostic_rows = [{"configuration": s["label"], "repeat": s["repeat"], **s["metrics"]} for s in diagnostics]
    write_csv(root / "diagnostics.csv", diagnostic_rows)
    original = groups["coro"][-1]
    changed_answered = statistics.median(s["metrics"]["answered_pct"] for s in diagnostics)
    changed_holds = sum(s["metrics"]["result"] == "HOLDS" for s in diagnostics)
    changed_p99 = statistics.median(s["metrics"]["p99_ms"] for s in diagnostics)
    p = manifest["machine"]
    text = ["# Лабораторная работа № 3. Этап 2: агрегатор цен", "",
            "Две реализации используют одну подготовку ключей и сборку ответа. "
            "[Блокирующая версия](../../../student-cpp/src/student_aggregator.cpp) ждёт `client.get()` "
            "в пуле работников, [корутинная](../../../student-cpp/src/coroutine_aggregator.cpp) — "
            "`co_await client.async_get()` на одном потоке координатора. [Условия задания](../../../README.md).", "",
            "## Стенд и методика", "",
            f"- CPU: {p['cpu']}; доступно P = {p['cpus']} логических CPU",
            f"- Система: {p['platform']}; governor: {p['governor']}",
            "- Режим CPU проверен перед каждым прогоном, после него и при каждом опросе STATS; смена режима останавливает серию",
            f"- Компилятор: {manifest['compiler']}; сборка `{manifest['flags']}`",
            f"- Пулы: {parameters['pools'][0]} и {parameters['pools'][1]}; первый соответствует исходной настройке реализации, второй вдвое больше по условию",
            f"- Клиент: {parameters['connections']} соединений; мок: {manifest['mock_threads']} потоков",
            f"- Сетка частот: {', '.join(map(str, parameters['rates']))} поисков/с; замеры заканчиваются на первом fails отдельно для каждой конфигурации",
            f"- Каждая точка: {parameters['repeats']} независимых прогона, каждый с прогревом {parameters['warmup']:g} с и замером {parameters['seconds']:g} с",
            "- Конфигурации чередуются между повторами; замеры выполняются последовательно",
            "- Каждый прогон запускает новый мок и новый стенд; исходные airlines.conf и searches.txt одинаковы, retries=2",
            "- При одной частоте у всех конфигураций одинаковые ID и последовательность поисков; при росте частоты за 20 секунд проходит больше шаблонов",
            "- Задержка считается от планового старта; дедлайн 300 мс, начало закрытия за 10 мс до него",
            "- На графиках медианы p99/answered отдельных прогонов и min–max; это не p99 объединённой выборки",
            f"- HOLDS для точки означает HOLDS во всех {parameters['repeats']} прогонах; первый fails — первая измеренная точка хотя бы с одним fails",
            "- Случайные задержки мока не имеют фиксированного seed: одинаковы распределения и вход, но не конкретные задержки",
            "- Пики maxInFlight мока относятся ко всему прогону, включая прогрев; средние нагрузки — к окну после прогрева",
            "- Все исходные команды, ответы, наблюдения, исходники и контрольные суммы сохранены; бинарники остаются локально в bin/", "",
            "## Корректность и границы HOLDS", "",
            "Во всех измеряемых окнах основных прогонов `wrong = orphans = LIMIT = 0`. Стенд проверяет суммы, статусы и порядок top; "
            "мок дополнительно проверен после завершения: запросов в работе нет, badLines=0, пики не выше лимитов. "
            "Общая стартовая частота удержана всеми конфигурациями во всех повторах.", "",
            "| Конфигурация | Последняя HOLDS, /с | Первая fails, /с | HOLDS в этой точке | Нарушенное условие |",
            "|---|---:|---:|---:|---|"]
    for name in names:
        points = groups[name]
        fail = points[-1]
        text.append(f"| {label(name)} | {points[-2]['rate']} | {fail['rate']} | {fail['holds_runs']}/{fail['runs']} | {fail['failure_reasons']} |")
    warmup_issues = [s for s in samples if s["observation"].get("warmup_orphans", 0)]
    if warmup_issues:
        text += ["", "**Отдельные наблюдения прогрева.** Глобальный STATS мока включает прогрев, который "
                 "штатный harness исключает из измерительных счётчиков. В нём обнаружены следующие orphans:", ""]
        for sample in warmup_issues:
            text.append(f"- {label(sample['label'])}, {sample['rate']}/с, прогон {sample['repeat']}: "
                        f"{sample['observation']['warmup_orphans']} в прогреве, {sample['metrics']['orphans']} в измерительном окне")
        text += ["", "Эти наблюдения сохранены и не заменены повторными запусками. Нулевые измерительные "
                 "счётчики не доказывают отсутствие проблем на всей траектории запуска при перегрузке; "
                 "поведение отмены во время такого прогрева требует отдельного разбора."]
    recovered = [s for s in samples if s.get("recovered_from_saved_output")]
    if recovered:
        text += ["", "После остановки сборщика один завершённый прогон восстановлен из сохранённых stdout, "
                 "STATS и наблюдений. Все основные метрики сохранены; счётчик CPU этого прогона отсутствует "
                 "и не подставлялся. Средние CPU в соответствующей точке агрегированы по оставшимся прогонам."]
    text += ["", "Это границы измеренной сетки, а не точные максимальные частоты: переход находится между последней HOLDS "
             "и первой fails. Единственный нестабильный прогон не скрывается усреднением.", "",
             "## Результаты", "",
             "`answered%` — доля нужных уникальных ключей, по которым мок успел отправить OK к обработке DONE; "
             "это не доля полностью оценённых маршрутов. `partial%` считает поиски хотя бы с одним UNPRICED "
             "и сохраняется отдельно в CSV; рост partial сам по себе не означает fails.", "",
             "| Конфигурация | Поисков/с | p99, мс, медиана [min; max] | answered, %, медиана [min; max] | late, %, max | HOLDS | Потоков, max | RSS, МБ, max |",
             "|---|---:|---:|---:|---:|---:|---:|---:|"]
    for name in names:
        for r in groups[name]:
            text.append(f"| {label(name)} | {r['rate']} | {r['p99_ms']:.1f} [{r['p99_ms_min']:.1f}; {r['p99_ms_max']:.1f}] "
                        f"| {r['answered_pct']:.2f} [{r['answered_pct_min']:.2f}; {r['answered_pct_max']:.2f}] "
                        f"| {r['late_pct_max']:.2f} | {r['holds_runs']}/{r['runs']} | {r['threads_max']:.0f} | {r['rss_mb_max']:.0f} |")
    for item in index:
        text += ["", f"![{Path(item['png']).stem}]({item['png']})", "", item["caption"]]
    text += ["", "## Закон Литтла и предел пула", "",
             f"В отдельном управляющем соединении каждые {parameters['sample_period'] * 1000:g} мс запрашивался штатный STATS мока. "
             "Он даёт число запросов в работе и накопленное число PRICE. Начало нагрузки оценено по первому PRICE между двумя опросами; "
             "из окна после прогрева убраны края по два интервала. Все конфигурации измерены с этим одинаковым наблюдателем.", "",
             "Для установившейся части окна вычислены `L = среднее inFlightNow`, `λ_PRICE = Δrequests / Δt`, "
             "`W = L / λ_PRICE`. Получается оценка `d = L / r` секунд удалённой работы на поиск, включая повторные попытки, "
             "и ориентир насыщения пула `r_pool ≈ B / d` по данным общей стартовой частоты.", "",
             "| Конфигурация | L при старте | PRICE/с | W, мс | d, с/поиск | B/d, поисков/с | L при первом fails |",
             "|---|---:|---:|---:|---:|---:|---:|"]
    for r in little:
        bound = f"{r['estimated_pool_rate']:.1f}" if r["estimated_pool_rate"] else "—"
        text.append(f"| {label(r['configuration'])} | {r['mean_in_flight']:.1f} | {r['price_rate']:.1f} "
                    f"| {r['mean_remote_ms']:.1f} | {r['remote_seconds_per_search']:.3f} | {bound} | {r['mean_in_flight_at_fail']:.1f} |")
    text.append("")
    for r in little:
        if r["estimated_pool_rate"]:
            inside = r["last_holds_rate"] <= r["estimated_pool_rate"] <= r["first_fails_rate"]
            text.append(f"Для пула {r['configuration'].removeprefix('blocking-p')} ориентир {r['estimated_pool_rate']:.1f}/с "
                        + ("лежит внутри" if inside else "лежит вне")
                        + f" измеренного интервала перехода ({r['last_holds_rate']}; {r['first_fails_rate']})/с.")
    text += ["", "Эта оценка не включает время работника до отправки и после ответа, передачу по сети и обработку координатором. "
             "Она не гарантирует 98% ответов: всплески, хвосты задержек и лимиты отдельных авиакомпаний могут нарушить HOLDS раньше "
             "среднего насыщения всего пула; состав прошедших через окно шаблонов также меняется с частотой. "
             "Удвоение B удваивает ориентир B/d при том же d, но измеренный предел дополнительно ограничен сервисами.", "",
             "## Причина первого fails", ""]
    for name in names:
        fail = groups[name][-1]
        saturated = [r for r in airline_rows if r["configuration"] == name and r["runs_at_limit"] > 0]
        peak_text = ", ".join(f"{r['airline']} ({r['peak_max']}/{r['limit']})" for r in saturated) or "не достигнуты"
        text += [f"**{label(name)}, {fail['rate']}/с.** Нарушения: {fail['failure_reasons']}. "
                 f"Среднее число запросов у мока — {fail['mean_in_flight']:.1f}, среднее потребление CPU всем процессом — "
                 f"{fail['cpu_cores_average']:.2f} ядра (по {fail['cpu_observed_runs']} прогонам); пики авиакомпаний у лимита: {peak_text}. "
                 "Достижение пика само по себе не доказывает постоянное насыщение конкретной авиакомпании; "
                 "лимиты не превышены, поскольку лишние задачи ожидают в очереди агрегатора.", ""]
        if fail["pool"]:
            text += [f"У мока в среднем находилось {100 * fail['mean_in_flight'] / fail['pool']:.1f}% от размера этого пула "
                     "запросов: соответствующие работники в это время ожидают get(). "
                     "Оставшиеся задачи конкурируют за освобождающиеся места и могут не успеть до остановки поиска.", ""]
            alternatives = [(other, next((r for r in groups[other] if r["rate"] == fail["rate"]), None))
                            for other in names if other != name]
            held = [label(other) for other, point in alternatives if point and point["result"] == "HOLDS"]
            if held:
                text += [f"На тех же {fail['rate']}/с все повторы удержали: {', '.join(held)}. "
                         "Это сравнение при одинаковых внешних лимитах подтверждает влияние размера пула на эту границу.", ""]
        if fail.get("coordinator_cores") is not None:
            text += [f"Координатор в установившемся окне использовал в среднем "
                     f"{100 * fail['coordinator_cores']:.1f}% одного логического CPU. "
                     "Показатель получен из /proc/PID/task/TID/stat; TID координатора определён по порядку создания "
                     "потоков в harness и агрегаторе, с проверкой ожидаемого числа потоков.", ""]
            if fail["coordinator_cores"] >= 0.85 and fail["p99_ms"] > 300:
                text += ["Почти полная занятость единственного координатора сочетается с просроченными ответами: "
                         "его очередь обработчиков не успевает обслуживать нагрузку, включая таймеры. "
                         "Отдельного профиля функций нет, поэтому доли сканирования waiting_, сборки ответа "
                         "и сетевых записей этим измерением не разделяются.", ""]
    text += [f"При той же частоте {original['rate']}/с выполнен отдельный контрольный эксперимент для корутин: "
             "лимиты всех авиакомпаний увеличены вдвое одновременно у мока и в kit. Задержки и входные поиски сохранены. "
             f"Медиана answered изменилась с {original['answered_pct']:.2f}% до {changed_answered:.2f}%, "
             f"p99 — с {original['p99_ms']:.1f} до {changed_p99:.1f} мс; HOLDS — {changed_holds}/{len(diagnostics)} прогонов.", ""]
    if changed_holds == len(diagnostics):
        text += ["После изменения только лимитов исходная частота снова удерживается. Это подтверждает влияние ограничений авиакомпаний "
                 "на найденную границу корутинной версии: устранение пула не устраняет очередь к внешним сервисам.", ""]
    else:
        text += ["Удвоение лимитов не восстановило устойчивый HOLDS. Его эффект виден в числах выше; "
                 "приписывать всю границу только лимитам по этому эксперименту нельзя.", ""]
    reproduce = (f"python3 lab3/student-cpp/bench_stage2.py full --series {root.name} "
                 f"--start-rate {parameters['start_rate']} --max-rate {parameters['max_rate']} "
                 f"--pools {' '.join(map(str, parameters['pools']))} --warmup {parameters['warmup']:g} "
                 f"--seconds {parameters['seconds']:g} --repeats {parameters['repeats']} "
                 f"--connections {parameters['connections']} --sample-period {parameters['sample_period']:g}")
    reproduce += " --rates " + " ".join(map(str, parameters["rates"]))
    if parameters["step"] is not None:
        reproduce += f" --step {parameters['step']}"
    text += ["Этот эксперимент хранится в diagnostics/ и не включён в основные графики и границы HOLDS исходного задания.", "",
             "## Ключевые моменты для защиты", "",
             "- **Настоящая отмена.** В блокирующей версии stop_token останавливает get(), который отправляет CANCEL. "
             "В корутинной cancellation_signal доходит до async_get(), и клиент также отправляет CANCEL. "
             "Просто перестать ждать результат недостаточно: удалённая работа продолжится, появятся orphans и занятые места в лимитах.",
             "- **Объединение ключей.** Один PRICE возвращает цены всех подходящих рейсов сегмента на день. "
             "prepare_search() объединяет одинаковые ключи внутри поиска; build_answer() выбирает цену нужного flight_id. "
             "Между поисками результаты не объединяются, поскольку цены зависят и от search_id.",
             "- **Продолжения.** Блокирующий работник после get() публикует accept_reply() координатору. "
             "Корутинное продолжение и обработчик co_spawn выполняются на control_, затем вызывают accept_reply() там же. "
             "Долгая обработка на единственном координаторе задержит другие ответы, таймеры и выдачу задач.",
             "- **Ресурсы.** threads и RSS относятся ко всему процессу стенда, включая клиентские потоки; "
             "одна корутина не означает отдельный поток ОС. Если p99 остаётся около 290 мс при падении answered, "
             "сохраняется своевременная выдача частичного ответа; если p99 растёт, обслуживание поиска тоже отстаёт от планового времени.", "",
             "## Файлы и повторный запуск", "",
             "- `benchmarks.csv` — сводка точек; `samples.csv` — каждый прогон",
             "- `little-law.csv`, `airline-peaks.csv` — расчёт нагрузки и пики по авиакомпаниям",
             "- `<конфигурация>/rate-*/run-*/` — команды, stdout/stderr, журнал мока, STATS и наблюдения",
             "- `diagnostics.csv`, `diagnostics/` — контрольный эксперимент с удвоенными лимитами",
             "- `manifest.json`, `source/`, `inputs/`, `bin/` — условия, снимки и контрольные суммы",
             "- `plots/index.json`, `plots/data.json`, `validation.json` — подписи, данные графиков и проверка полноты",
             "- `thread-cpu.csv` внутри прогонов — загрузка потоков; `audit.json` — независимая сверка исходного вывода, таблиц и графиков", "",
             "```bash", reproduce,
             f"python3 lab3/student-cpp/bench_stage2.py plot --series {root.name}", "```", "",
             "Первая команда продолжает серию, проверяя контрольные суммы готовых прогонов. Вторая перестраивает отчёт без новых измерений. "
             "Для другой машины, исходников или параметров нужно новое имя серии.", ""]
    (root / "README.md").write_text("\n".join(text))
