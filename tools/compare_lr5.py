#!/usr/bin/env python3
"""
Порівняння трьох підходів (методичка ЛР5 §9.4) -> docs/comparison.md.

Колонки: super loop (тег lab3), FreeRTOS (тег lab4), QP/C на FreeRTOS (поточне дерево). Усі три прошивки виміряно
тим самим стендом Wokwi, тими самими сценаріями (`tools/run_scenarios.py --fw lr3|lr4|lr5`) в один день.
Вхід: docs/metrics/results-lr{3,4,5}.json (tools/analyze_metrics.py --fw ...), логи docs/metrics/runs-lr{4,5}/,
записи аналізатора docs/captures/cmp/, звіти пам'яті memory.md, memory-lr4.md, memory-lr5.md.
Методи ті самі, що в tools/compare.py (ЛР4): функції звідти.
"""
import pathlib
import re
import sys

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
import compare as c  # noqa: E402

ROOT = c.ROOT
MET = c.MET
OUT = ROOT / "docs" / "comparison.md"
NAMES = ("super loop", "FreeRTOS", "QP/C")


def fmt(v, kind):
    if kind == "us":
        return c.fmt_us(v)
    return c.fmt_n(v, " %" if kind == "pct" else "")


def uart_lines(sig, name, baud=115200):
    """Рядки UART з запису аналізатора: [(початок, кінець, текст)], нс."""
    edges = sig.get(name, [])
    bit = 1e9 / baud
    import bisect
    ts = [t for t, _ in edges]

    def lvl(t):
        i = bisect.bisect_right(ts, t) - 1
        return edges[i][1] if i >= 0 else 1
    out, cur, t0, k = [], "", None, 0
    while k < len(edges):
        t, v = edges[k]
        if v == 0 and lvl(t - 1) == 1:
            b = sum(lvl(t + bit * (1.5 + j)) << j for j in range(8))
            t0 = t if t0 is None else t0
            ch = chr(b)
            cur += ch
            end = t + bit * 10
            if ch == "\n":
                out.append((t0, end, cur.strip()))
                cur, t0 = "", None
            while k < len(edges) and edges[k][0] < end - bit / 2:
                k += 1
            continue
        k += 1
    return out


def dump_duration_us(fw, name="sc1-dump-tx"):
    """Від кінця команди dump (VCP_RX) до кінця рядка DUMP,END (VCP_TX); найдовший з повторів."""
    s = vcd(fw, name)
    if not s:
        return None
    rx = [e for _, e, t in uart_lines(s, "VCP_RX") if t == "dump"]
    tx = [e for _, e, t in uart_lines(s, "VCP_TX") if t.startswith("DUMP,END")]
    d = []
    for r in rx:
        nxt = [t for t in tx if t > r]
        if nxt:
            d.append(nxt[0] - r)
    return max(d) / 1000 if d else None


def p_long_span_us(fw, name, gap_ns=200_000_000):
    """Тривалість довгої операції з аналізатора. ЛР3, ЛР4 тримають P_LONG увесь dump одним імпульсом; ЛР5 піднімає
    P_LONG на кожне читання сторінки (Traj працює кроками), тож операція — серія імпульсів з проміжками < 200 мс:
    від першого фронту серії до останнього спаду. Береться найдовша серія."""
    s = vcd(fw, name)
    if not s:
        return None
    best, start, last = 0, None, None
    for t, v in s["P_LONG"]:
        if v == 1:
            if start is None or t - last > gap_ns:
                start = t
        else:
            last = t
            if start is not None:
                best = max(best, t - start)
    return best / 1000 if best else None


def loc_lean():
    """Рядки App/ ЛР5 без коду збірок сценаріїв (#if APP_SCN ...) і cap (#if APP_CAP ...)."""
    total = 0
    for f in (ROOT / "firmware" / "App").rglob("*.[ch]"):
        if f.name == "scenario.h":
            continue
        depth, skip = 0, []
        for line in f.read_text().splitlines():
            st = line.strip()
            if st.startswith("#if"):
                skip.append(bool(re.match(r"#if.*\bAPP_(SCN|CAP)\b", st)) and "!APP_CAP" not in st and "!= SCN" not in st)
                continue
            if st.startswith("#endif"):
                skip and skip.pop()
                continue
            if st.startswith(("#else", "#elif")):
                if skip:
                    skip[-1] = False if skip[-1] else skip[-1]
                continue
            if any(skip) or not st or re.match(r"\s*(/\*|\*|//)", line):
                continue
            total += 1
    return total


def winner(vals, lower=True, need=None, tie=0.05):
    """Кращий з урахуванням вимоги: якщо кілька підходів у межах вимоги з малою різницею — «≈»."""
    ok = [(v, n) for v, n in zip(vals, NAMES) if v is not None]
    if len(ok) < 2:
        return "—"
    best = min(v for v, _ in ok) if lower else max(v for v, _ in ok)
    near = [n for v, n in ok if abs(v - best) <= tie * max(abs(best), 1e-9) or v == best]
    if need is not None:
        inside = [n for v, n in ok if (v <= need if lower else v >= need)]
        if len(inside) >= 2 and set(near) <= set(inside):
            near = inside if len(inside) == len(ok) else near
            if len(inside) == len(ok):
                return "≈ (усі в межах вимоги)"
    return " ≈ ".join(near) if len(near) < len(ok) else "≈"


def main():
    r = [c.load(f) for f in ("lr3", "lr4", "lr5")]
    rows = []

    def add(metric, scen, vals, kind, need_txt, how, lower=True, need=None):
        cells = " | ".join(fmt(v, kind) for v in vals)
        d = c.diff(vals[1], vals[2], kind)
        rows.append(f"| {metric} | {scen} | {cells} | {d} | {need_txt} | {winner(vals, lower, need)} | {how} |")

    def each(fn, *a):
        return [fn(x, *a) for x in r]

    add("Затримка реакції на кнопку, max", "S3", each(c.stat, "s3", "btn_latency"), "us", "≤ 100 мс (FR-06)",
        "лічильник МК", need=100000)
    w = [(x.get("wire", {}).get("button_s3") or {}).get("max") for x in r]
    add("Затримка реакції на кнопку, max", "S3", w, "us", "≤ 100 мс (FR-06)", "аналізатор: BTN → P_REACT", need=100000)
    add("Затримка кнопки під час dump, max", "6.2.2", each(c.stat, "sc2-btn-long", "btn_latency"), "us", "≤ 100 мс",
        "лічильник МК", need=100000)
    add("Затримка кнопки без навантаження, max", "6.2.2", each(c.stat, "sc2-btn-idle", "btn_latency"), "us",
        "≤ 100 мс", "лічильник МК", need=100000)
    for s in ("s1", "s2", "s3"):
        add("Джитер IMU, max", s.upper(), each(c.jit, s, "max"), "us", "≤ 0,5 мс (FR-01)", "лічильник МК", need=500)
    for s in ("s2", "s3"):
        add("Пропущені запуски IMU", s.upper(), each(c.jit, s, "missed"), "n", "0 (FR-01)", "лічильник МК", need=0)
        add("Порушення ±0,5 мс", s.upper(), each(c.jit, s, "viol"), "n", "0 (FR-01)", "лічильник МК", need=0)
    add("Помилки читання IMU", "S3", each(c.cnt, "s3", "imu_err"), "n", "—", "лічильник МК")
    for s in ("s2", "s3"):
        add("Команда → відповідь, max", s.upper(), each(c.stat, s, "cmd_latency"), "us", "≤ 100 мс (FR-09)",
            "лічильник МК", need=100000)
    for s in ("s2", "fr03"):
        add("Рух → запис CCR, max", s.upper(), each(c.stat, s, "e2e_latency"), "us", "≤ 50 мс (FR-03)",
            "лічильник МК", need=50000)
    add("Втрачені байти UART", "6.2.3 потік", each(c.cnt, "sc3-flood", "rx_dropped"), "n", "0", "лічильник ISR",
        need=0)
    add("Команда → відповідь під час dump, max", "6.2.3 потік", each(c.stat, "sc3-flood", "cmd_latency"), "us",
        "≤ 100 мс", "лічильник МК", need=100000)
    add("Час довгої операції (dump 500 семплів)", "6.2.1", [dump_duration_us(f) for f in ("lr3", "lr4", "lr5")],
        "us", "—", "аналізатор: кінець команди dump (VCP_RX) → кінець рядка DUMP,END (VCP_TX), max з 4")
    add("Джитер IMU під час стирання 16 секторів", "6.2.1", each(c.jit, "sc1-erase", "max"), "us", "≤ 0,5 мс",
        "лічильник МК", need=500)
    f8 = [(x.get("fr08") or {}).get("diff_ms") for x in r]
    add("FR-08: модуль різниці тривалостей PLAY і REC, 60 с", "fr07-08", [v and round(abs(v) * 1000) for v in f8], "us",
        "≤ 20 мс (FR-08)", "мітки МК REC/PLAY,DONE", need=20000)
    for s in ("s1", "s2", "s3"):
        add("Завантаження CPU, max", s.upper(), each(c.load_max, s), "pct", "—",
            "ЛР3: зайнятість циклу; ЛР4, ЛР5: 100 % − IDLE")
    boot = [((x.get("boot") or {}).get("first_imu_us") or [None])[0] for x in r]
    add("Час від скидання до першого виміру IMU", "6.2.7", boot, "us", "≤ 500 мс", "мітка МК", need=500000)

    def ceiling(rows_):
        ok = [x["imu_runs"] / 3 for x in rows_ if x.get("viol") == 0]
        return round(max(ok)) if ok else None

    add("Стеля частоти IMU без порушень, Гц", "6.2.5", [ceiling(x.get("sweep") or []) for x in r], "n",
        "≥ 200 Гц (FR-01)", "лічильник МК", lower=False, need=200)
    f3, ram3 = c.mem_lr3()
    f4, ram4, _ = c.mem_lr4()
    f5 = ram5 = None
    m5 = MET / "memory-lr5.md"
    if m5.exists():
        t = m5.read_text(encoding="utf-8")
        f5 = int(re.search(r"\| FLASH \| (\d+) Б", t)[1])
        ram5 = int(re.search(r"\| RAM \| (\d+) Б", t)[1])
    add("Flash, всього, Б", "—", [f3, f4, f5], "n", "≤ 32 768 Б", "`--print-memory-usage`", need=32768)
    add("RAM, статично (data + bss + резерви), Б", "—", [ram3, ram4, ram5], "n", "≤ 12 288 Б",
        "`--print-memory-usage`", need=12288)
    loc = [c.loc(["firmware/App"], "refs/tags/lab3"), c.loc(["firmware/App", "firmware/Rtos"], "refs/tags/lab4"),
           c.loc(["firmware/App"])]
    add("Рядків коду прикладного шару", "—", loc, "n", "—", "без порожніх і коментарів; ЛР3: App/; ЛР4: App/ + Rtos/; "
        "ЛР5: App/ з кодом сценаріїв §9")
    add("Рядків коду прикладного шару без сценаріїв і cap", "—", [None, None, loc_lean()], "n", "—",
        "ЛР5: App/ без блоків `#if APP_SCN`, `#if APP_CAP` і scenario.h")

    o = ["# Порівняння трьох підходів: super loop, FreeRTOS, QP/C на FreeRTOS", "",
         "Генерується `tools/compare_lr5.py`. Колонки — прошивки з тегів `lab3`, `lab4` і поточна (ЛР5). Усі три виміряно "
         "тим самим стендом Wokwi, тими самими сценаріями й тим самим інструментом (`tools/run_scenarios.py --fw "
         "lr3|lr4|lr5`) в один день. Порівнюється максимум; для метрик з вимогою PRD вердикт — за максимумом у S3. "
         "«Різниця» — ЛР5 мінус ЛР4. Таймінги виміряно в моделі Wokwi (обчислення ≈ 7 разів повільніші за кристал).", "",
         "## Фінальна таблиця (§9.4)", "",
         "| Метрика | Сценарій | Super loop (ЛР3) | FreeRTOS (ЛР4) | QP/C (ЛР5) | ЛР5 − ЛР4 | Вимога PRD | Кращий | Спосіб |",
         "|---|---|---:|---:|---:|---|---|---|---|"] + rows

    # ---- метрики ОС і QP для ЛР4 і ЛР5 ----
    o += ["", "## Завантаження, стеки, черги (S3)", ""]
    for fw, title in (("lr4", "ЛР4"), ("lr5", "ЛР5")):
        ts = c.os_tasks(c.log(fw, "s3"))
        if ts:
            o += [f"**{title}**, завантаження за задачами (вікно {ts['span_s']} с, сума сесій, різниця знімків `tasks`): "
                  + ", ".join(f"{k} {v} %" for k, v in sorted(ts["share"].items(), key=lambda kv: -kv[1]))
                  + (f"; перемикань контексту {ts['switches_per_s']}/с." if ts["switches_per_s"] else "."), ""]
        st, msp = c.os_stack(c.log(fw, "s3"))
        if st:
            res = sum(s * 4 for s, _ in st.values()) + (msp[1] if msp else 0)
            used = sum((s - f) * 4 for s, f in st.values()) + (msp[0] if msp else 0)
            o += [f"**{title}**, стеки: зарезервовано {res} Б, використано {used} Б (з MSP). "
                  + ", ".join(f"{k} {(s - f)}/{s}" for k, (s, f) in st.items()) + " слів.", ""]
    q = c.log("lr5", "s3")
    qmax = {}
    for name, used, size in re.findall(r"QUEUE (\w+) max_used=(\d+)/(\d+)", q):
        qmax[name] = (max(int(used), qmax.get(name, (0, 0))[0]), int(size))
    dmin = {}
    for name, free, size in re.findall(r"DEFER (\w+) min_free=(\d+)/(\d+)", q):
        dmin[name] = (min(int(free), dmin.get(name, (10 ** 9, 0))[0]), int(size))
    pmin = {}
    for name, free, size in re.findall(r"POOL (\d+) min_free=(\d+)/(\d+)", q):
        pmin[name] = (min(int(free), pmin.get(name, (10 ** 9, 0))[0]), int(size))
    if qmax:
        o += ["**ЛР5, черги і пули після S3** (`qstat`, найгірше з трьох сесій):", "",
              "| Об'єкт | Найбільше заповнення / місць | Запас |", "|---|---:|---:|"]
        o += [f"| черга {k} | {u}/{s} | {s - u} |" for k, (u, s) in qmax.items()]
        o += [f"| відкладені {k} | {s - f}/{s} | {f} |" for k, (f, s) in dmin.items()]
        o += [f"| пул {k} | {s - f}/{s} блоків | {f} |" for k, (f, s) in pmin.items()]
        lost = re.findall(r"LOST lines=(\d+) logs=(\d+) defer=(\d+) rec=(\d+) orient=(\d+)", q)
        if lost:
            o += ["", "Втрати подій у S3 (lines, logs, defer, rec, orient): " + ", ".join(
                "/".join(x) for x in lost) + " (по сесіях)."]
    for fw, title in (("lr4", "ЛР4"), ("lr5", "ЛР5")):
        sw_, tick_ = c.os_ctxsw(c.log(fw, "os-ctxsw"))
        if sw_:
            o += ["", f"**{title}, вартість ОС** (`ctxsw`, такти моделі, 48 МГц): перемикання контексту "
                  + "; ".join(f"{a}/{b}/{m}" for a, b, m in sw_) + " (min/avg/max: HOLD; під час dump), тік "
                  + "; ".join(f"{a}/{b}/{m}" for a, b, m in tick_) + "."]
    o += scenarios_9()
    OUT.write_text("\n".join(o) + "\n", encoding="utf-8")
    print(f"written {OUT}: {len(rows)} rows")


# ---- §9.2–9.3: сценарії ЛР4 у термінах QP/C і специфічні для QP/C ------------------------------------------------
def vcd(fw, name):
    import analyze_captures as ac  # noqa: E402
    p = ROOT / "docs" / "captures" / "cmp" / f"{fw}-{name}.vcd"
    return ac.load_vcd(p) if p.exists() else None


def pulses(sig):
    out, rise = [], None
    for t, v in sig:
        if v == 1:
            rise = t
        elif rise is not None:
            out.append((rise, t - rise))
            rise = None
    return out


def max_gap_ms(sig):
    p = [t for t, v in sig if v == 1]
    return round(max((b - a for a, b in zip(p, p[1:])), default=0) / 1e6, 1)


def last_line(text, pat):
    m = re.findall(pat, text)
    return m[-1] if m else None


def blk_of(text):
    """Останній блок stats у тексті логу (ті самі регулярні вирази, що в analyze_metrics)."""
    import analyze_metrics as am  # noqa: E402
    b = am.blocks(text)
    return b[-1] if b else None


def jit_txt(b, key="imu"):
    if not b or key not in b["jit"]:
        return "—"
    j = b["jit"][key]
    return f"{c.fmt_us(j['min'])} … +{c.fmt_us(j['max'])}, пропусків {j['missed']}, порушень {j['viol']} з {j['n']}"


def scenarios_9():
    lg5 = lambda n: c.log("lr5", n)  # noqa: E731
    o = ["", "## Сценарії ЛР4 у термінах QP/C (§9.2)", ""]
    inv4 = re.findall(r"INV,kind=(\w+),hold_us=\d+,medium_us=\d+,wait_us=(\d+)", c.log("lr4", "os-inv"))
    inv5 = re.findall(r"INV,kind=(\w+),hold_us=\d+,medium_us=\d+,wait_us=(\d+)", lg5("os-inv"))
    inv5m = re.findall(r"INV,kind=(\w+),hold_us=\d+,medium_us=\d+,wait_us=(\d+)", lg5("os-inv-mutex"))

    def agg(rows, kind):
        v = [int(w) for k, w in rows if k == kind]
        return (f"{c.fmt_us(min(v))} … {c.fmt_us(max(v))} ({len(v)} повтори)") if v else "—"

    gaps = {n: max_gap_ms(s["P_IMU"]) for n, s in (("os-inv", vcd("lr5", "os-inv")),
                                                      ("os-inv-mutex", vcd("lr5", "os-inv-mutex"))) if s}
    o += ["### Інверсія пріоритетів", "",
          "Та сама конфігурація, що в ЛР4: власник ресурсу тримає його 50 мс, задача середнього пріоритету 100 мс займає "
          "процесор, клієнт високого пріоритету чекає. ЛР4: `long` (1) тримає, `log` (2) займає процесор, `cli` (3) "
          "чекає. ЛР5: власник Traj (2), середній — Console (3, кроки по ≤ 1 мс подіями собі), клієнт — Sensor (5).", "",
          "| Прошивка | Механізм | Очікування клієнта | Найдовша перерва відліків Sensor |", "|---|---|---:|---:|",
          f"| ЛР4 | м'ютекс (успадкування пріоритету) | {agg(inv4, 'mutex')} | — |",
          f"| ЛР4 | двійковий семафор | {agg(inv4, 'binsem')} | — |",
          f"| ЛР5 | AO-власник вище за клієнта (§5.8) | {agg(inv5, 'ao_ceiling')} | {gaps.get('os-inv', '—')} мс |",
          f"| ЛР5 | AO-власник на своєму пріоритеті 2 | {agg(inv5, 'ao_own_prio')} | {gaps.get('os-inv', '—')} мс |",
          f"| ЛР5, збірка mutex | м'ютекс FreeRTOS у обробниках | {agg(inv5m, 'mutex')} | {gaps.get('os-inv-mutex', '—')} мс |",
          f"| ЛР5, збірка mutex | двійковий семафор | {agg(inv5m, 'binsem')} | {gaps.get('os-inv-mutex', '—')} мс |", "",
          "Перерва відліків — найдовший проміжок між імпульсами P_IMU за весь сценарій (аналізатор): клієнт AO-власника "
          "чекає відповіді подією і далі читає сенсор, клієнт м'ютекса стоїть у обробнику.", ""]
    for name, title in (("os-stack", "Переповнення стека (стек Sensor 112 слів, виміряно 127)"),):
        t = lg5(name)
        f = re.findall(r"FATAL[^\r\n]*", t)
        o += [f"### {title}", "", f"ЛР5: `{f[0]}` одразу після самотесту MCU (`runs-lr5/{name}.log`); у ЛР4 стек `imu` "
              "96 слів дав `FATAL stack overflow in imu`." if f else "немає логу", ""]
    stv = lg5("os-starve")
    m = re.search(r"STARVE,ao=Ctrl,posts=(\d+),ms=(\d+)", stv)
    ts = c.os_tasks(stv)
    b = blk_of(stv)
    o += ["### Голодування", ""]
    s4 = c.log("lr4", "os-starve")
    m4 = re.search(r"STARVE,flag_seen=(\d+),waited_ms=(\d+)", s4)
    t4 = c.os_tasks(s4)
    if m4 and t4:
        o.append(f"ЛР4: `cli` (3) {m4[2]} мс активно чекав прапорця від `long` (1), побачено: {m4[1]}. Частка процесора: "
                 + ", ".join(f"{k} {v} %" for k, v in sorted(t4["share"].items(), key=lambda kv: -kv[1])) + ".")
    if m:
        o.append(f"Controller (6) {m[2]} мс надсилав собі подію: {m[1]} подій, кожна — короткий RTC-крок.")
    if ts:
        o.append("Частка процесора за вікно: " + ", ".join(f"{k} {v} %" for k, v in sorted(ts["share"].items(),
                                                                                       key=lambda kv: -kv[1])) + ".")
    if b:
        o.append(f"Sensor за вікно: джитер {jit_txt(b)}.")
    o.append("")
    qf = last_line(lg5("os-qflood"), r"QFLOOD,api=([\w=,_]+?),depth=(\d+),sent=(\d+),lost=(\d+),servo_qmax=(\d+)")
    qn = re.findall(r"FATAL[^\r\n]*", lg5("os-qflood-nomarg"))
    pl = re.findall(r"FATAL[^\r\n]*", lg5("os-pool1"))
    o += ["### Вичерпання черги і пулу (§9.3.4, §9.3.5)", "",
          "| Збірка | Що | Результат |", "|---|---|---|"]
    q4 = re.findall(r"QFLOOD,timeout_ms=(\d+),depth=(\d+),sent=(\d+),lost=(\d+),producer_us=(\d+)", c.log("lr4", "os-qflood"))
    for t_, d_, s_, l_, p_ in q4:
        o.append(f"| ЛР4 | 50 записів у `q_log` ({d_}), timeout {t_} мс | надіслано {s_}, втрачено {l_}, відправник {c.fmt_us(int(p_))} |")
    if qf:
        o.append(f"| faults | 50 подій з переривання тіку в чергу Servo ({qf[1]}), `QACTIVE_POST_X_FROM_ISR`, запас 1 | "
                 f"надіслано {qf[2]}, втрачено {qf[3]} з лічильником, найбільше заповнення {qf[4]}/{qf[1]} |")
    if qn:
        o.append(f"| qflood-nomarg | те саме через `QACTIVE_POST_FROM_ISR` | `{qn[0]}`, перезапуск |")
    if pl:
        o.append(f"| pool1 | малий пул — 1 блок | `{pl[0]}` на старті, ще до банера; цикл перезапусків |")
    o.append("")
    # тік 200 Гц
    rows = []
    for title, a, b_ in (("S1", "s1", "s1-tick200"), ("S3, сесія 1", "s3-p1", "s3-tick200-p1")):
        ba, bb = blk_of(lg5(a)), blk_of(lg5(b_))
        if ba and bb:
            rows.append(f"| {title} | {jit_txt(ba)} | {jit_txt(bb)} |")
    sw1, t1 = c.os_ctxsw(lg5("os-ctxsw"))
    sw2, t2 = c.os_ctxsw(lg5("os-ctxsw-tick200"))
    if rows:
        o += ["### Частота тіку 1000 і 200 Гц", "", "| Сценарій | 1000 Гц: джитер IMU | 200 Гц: джитер IMU |",
              "|---|---|---|"] + rows
        if t1 and t2:
            o += ["", f"Обробник тіку (HOLD, такти, avg): 1000 Гц — {t1[0][1]}, частка {t1[0][1] * 1000 / 48e4:.2f} %; "
                  f"200 Гц — {t2[0][1]}, частка {t2[0][1] * 200 / 48e4:.2f} % процесора. При 200 Гц `ao_ms(1)` дає 5 мс: "
                  "брязкіт B1 (20 мс) і опитування BUSY флеш квантуються до 5 мс."]
        o.append("")
    # §9.3
    o += ["## Сценарії, специфічні для QP/C (§9.3)", ""]
    b3, bm = blk_of(lg5("s3")), None
    tm = lg5("s3-mutex")
    bw = re.findall(r"BUSWAIT n=(\d+) max_us=(\d+) timeouts=(\d+)", tm)
    bm = blk_of(tm)
    qs = lambda t, ao: max((int(u) for u in re.findall(rf"QUEUE {ao} max_used=(\d+)/", t)), default=None)  # noqa
    ib = lambda t: sum(int(x) for x in re.findall(r"i2c_busy=(\d+)", t.split("STATS,RESET")[-1]) or [0])  # noqa
    o += ["### 1. М'ютекс проти AO-власника (S3)", "",
          "| Метрика | AO-власники (основна) | Шина під м'ютексом (збірка mutex) |", "|---|---|---|",
          f"| Найдовше очікування шини Sensor | 0 (Sensor — власник I2C) | "
          f"{max((int(x[1]) for x in bw), default=0) / 1000:.1f} мс, {sum(int(x[2]) for x in bw)} без доступу з "
          f"{sum(int(x[0]) for x in bw)} |",
          f"| Джитер Sensor | {jit_txt(b3)} | {jit_txt(bm)} |",
          f"| Черга Sensor, найбільше заповнення | {qs(lg5('s3'), 'Sensor')}/6 | {qs(tm, 'Sensor')}/6 |", ""]
    rows = []
    for title, n in (("основна", "q-flash"), ("block-flash", "q-flash-block"), ("long-step", "q-flash-long")):
        t = lg5(n)
        b = blk_of(t)
        if b:
            st = b["stat"]
            rows.append(f"| {title} | {c.fmt_us(st['cmd_latency']['max'])} | {qs(t, 'Traj')}/12 | "
                        f"{c.fmt_us(st['flash_prog']['max'])} | {c.fmt_us(b['jit']['imu']['max'])} |")
    if rows:
        o += ["### 2–3. Блокування і довгий RTC-крок у Traj (erase + status кожні 100 мс + запис 5 с)", "",
              "| Збірка | Команда → відповідь, max | Черга Traj, max | Програмування сторінки, max | Джитер IMU, max |",
              "|---|---:|---:|---:|---:|"] + rows + [""]
    rows = []
    for title, n in (("основна", "q-sensor"), ("block-sensor: 5 мс у обробнику", "q-sensor-block")):
        t = lg5(n)
        b = blk_of(t)
        if b:
            rows.append(f"| {title} | {jit_txt(b)} | {b['cnt'].get('imu_err')} | {qs(t, 'Sensor')}/6 |")
    if rows:
        o += ["| Sensor (LIVE, 5 с) | Джитер IMU | imu_err | Черга Sensor, max |", "|---|---|---:|---:|"] + rows + [""]
    rows = []
    for title, n in (("основна", "sc2-btn-idle"), ("slow-ctrl: 30 мс кожні 100 мс", "sc2-btn-idle-slow")):
        b = blk_of(lg5(n))
        if b:
            rows.append(f"| {title} | {c.fmt_us(b['stat']['btn_latency']['max'])} | {jit_txt(b)} | "
                        f"{b.get('load', {}).get('max')} % |")
    if rows:
        o += ["| Controller з довгим кроком (50 натискань) | Реакція на B1, max | Джитер IMU | Завантаження |",
              "|---|---:|---|---:|"] + rows + [""]
    for n, title in (("q-optimeout", "op-timeout (крок — сектор)"), ("q-optimeout-long", "long-step (крок — уся операція)")):
        t = lg5(n)
        if not t:
            continue
        lines = [x for x in re.findall(r"(ERR,timeout,op=(?:dump|erase)|DUMP,END,session=\d+,samples=\d+,pages=\d+,crc=\w+|"
                                       r"ERASE,DONE,sectors=\d+)", t)]
        o.append(f"**{title}**, таймаут 200 мс: " + "; ".join(lines) + f" (`runs-lr5/{n}.log`).")
        s = vcd("lr5", n)
        if s:
            p = pulses(s["P_LONG"])
            if p:
                last = max(p, key=lambda x: x[0])
                o.append(f"Найширший імпульс P_LONG: {max(w for _, w in p) / 1e6:.1f} мс.")
    o.append("")
    o += ["### 7–8. Відмова сенсора і збій шини (sc4-fault)", "", "| Прошивка | ERR,IMU lost, мс | IMU,restored, мс |",
          "|---|---|---|"]
    for fw, title in (("lr3", "ЛР3"), ("lr4", "ЛР4"), ("lr5", "ЛР5")):
        f = (c.load(fw).get("fault") or {})
        o.append(f"| {title} | {', '.join(map(str, f.get('lost_ms', []))) or '—'} | "
                 f"{', '.join(map(str, f.get('restored_ms', []))) or '—'} |")
    return o


if __name__ == "__main__":
    main()
