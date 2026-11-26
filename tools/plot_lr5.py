#!/usr/bin/env python3
"""
Рисунки звіту ЛР5 із записів логічного аналізатора Wokwi (docs/captures/cmp/*.vcd) -> docs/lab_5/img/*.svg.

  ao_timeline.svg      хронологія AO (методичка ЛР5 §8.2): пріоритет поточної задачі на PB12..PB14
                       (traceTASK_SWITCHED_IN), натискання B1 посеред dump — видно витіснення Traj і Console
                       задачами Controller і Sensor; сценарій os-trace.
  button_dump_cmp3.svg кнопка під час dump (sc2-btn-long) для трьох прошивок на однаковій шкалі.
"""
import pathlib
import sys

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
import analyze_captures as ac  # noqa: E402
import analyze_metrics as am  # noqa: E402
from plot_lr3 import LEFT, ROW, W  # noqa: E402
from plot_lr4 import btn_window, panel  # noqa: E402

ROOT = pathlib.Path(__file__).resolve().parent.parent
CMP = ROOT / "docs" / "captures" / "cmp"
OUT = ROOT / "docs" / "lab_5" / "img"
LANES = [(6, "Controller", "#b91c1c"), (5, "Sensor", "#1d4ed8"), (4, "Servo", "#7c3aed"), (3, "Console", "#0f766e"),
         (2, "Traj", "#b45309"), (0, "IDLE", "#9ca3af")]


def prio_intervals(sig, t0, t1):
    """Пріоритет поточної задачі з трьох ліній -> [(початок, кінець, пріоритет)]."""
    times = sorted({t for n in ("PRIO0", "PRIO1", "PRIO2") for t, _ in sig[n] if t0 <= t <= t1} | {t0, t1})
    out = []
    for a, b in zip(times, times[1:]):
        p = sum(ac.level_at(sig[f"PRIO{i}"], a) << i for i in range(3))
        if out and out[-1][2] == p:
            out[-1] = (out[-1][0], b, p)
        else:
            out.append((a, b, p))
    return out


def ao_timeline():
    sig = ac.load_vcd(CMP / "lr5-os-trace.vcd")
    press = am.presses(sig["BTN"][1:])[0]
    react = am.edges(sig["P_REACT"], 1)
    r, _ = am.next_after(react, press)
    t0, t1 = press - 6_000_000, press + 14_000_000
    x = lambda t: LEFT + (t - t0) * (W - LEFT - 20) / (t1 - t0)  # noqa: E731
    iv = prio_intervals(sig, t0, t1)
    h = 40 + 28 * len(LANES) + 3 * ROW + 60
    o = [f'<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 {W} {h}" font-family="Arial" font-size="12">',
         f'<rect width="{W}" height="{h}" fill="white"/>',
         '<text x="10" y="20" font-size="14" font-weight="bold">Хронологія AO: натискання B1 посеред dump '
         '(ЛР5, os-trace; пріоритет поточної задачі на PB12..PB14)</text>']
    y0 = 40
    for i, (p, name, col) in enumerate(LANES):
        y = y0 + 28 * i
        o.append(f'<text x="10" y="{y + 15}">{name} ({p})</text>')
        o.append(f'<line x1="{LEFT}" y1="{y + 20}" x2="{W - 20}" y2="{y + 20}" stroke="#e5e7eb"/>')
        for a, b, q in iv:
            if q == p:
                o.append(f'<rect x="{x(a):.1f}" y="{y + 4}" width="{max(x(b) - x(a), 0.8):.1f}" height="16" fill="{col}"/>')
    top = y0 + 28 * len(LANES) + 10
    names = ["BTN", "P_REACT", "VCP_TX"]
    for i, n in enumerate(names):
        yy = top + ROW * i + 22
        o.append(f'<text x="10" y="{yy - 6}">{n}</text>')
        from plot_lr3 import trace  # noqa: E402
        o.append(trace(sig[n], t0, t1, yy, x))
    for v, txt, dx, anchor in ((press, "B1", -4, "end"), (r, f"реакція {(r - press) / 1e6:.2f} мс", 4, "start")):
        o.append(f'<line x1="{x(v):.1f}" y1="{y0}" x2="{x(v):.1f}" y2="{top + ROW * len(names)}" stroke="#b91c1c" '
                 'stroke-dasharray="4 3"/>')
        o.append(f'<text x="{x(v) + dx:.1f}" y="{y0 - 4}" fill="#b91c1c" text-anchor="{anchor}">{txt}</text>')
    for k in range(0, 21, 2):
        tx = t0 + k * 1_000_000
        o.append(f'<text x="{x(tx) - 8:.1f}" y="{h - 26}" fill="#555">{k - 6}</text>')
    o.append(f'<text x="{LEFT}" y="{h - 8}" fill="#555">мс від натискання; час на дроті, логічний аналізатор Wokwi. '
             'Код 0 — задача простою (у ній — події консолі)</text></svg>')
    OUT.mkdir(parents=True, exist_ok=True)
    (OUT / "ao_timeline.svg").write_text("\n".join(o), encoding="utf-8")
    shares = {}
    for a, b, q in prio_intervals(sig, sig["BTN"][0][0], sig["BTN"][-1][0]):
        shares[q] = shares.get(q, 0) + b - a
    print("ao_timeline: реакція", round((r - press) / 1e6, 3), "мс")


def button_dump_cmp3():
    rows = [(fw, *btn_window(fw), title) for fw, title in (("lr3", "ЛР3, super loop (тег lab3)"),
                                                           ("lr4", "ЛР4, FreeRTOS (тег lab4)"),
                                                           ("lr5", "ЛР5, QP/C на FreeRTOS"))]
    span = max(lp[1] for _, _, lp, _, _, _ in rows) + 80_000_000
    names = ["P_LONG", "BTN", "P_REACT", "P_IMU"]
    h = 40 + 3 * (26 + ROW * len(names) + 16) + 30
    o = [f'<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 {W} {h}" font-family="Arial" font-size="12">',
         f'<rect width="{W}" height="{h}" fill="white"/>',
         '<text x="10" y="20" font-size="14" font-weight="bold">Кнопка B1 під час dump (sc2-btn-long): три підходи</text>']
    y = 30
    for fw, sig, lp, t, r, title in rows:
        t0 = lp[0] - 40_000_000
        y = panel(o, sig, names, t0, t0 + span, y, [(t, r, "P_REACT", f"реакція {(r - t) / 1e6:.2f} мс")], title)
    o.append(f'<text x="{LEFT}" y="{h - 10}" fill="#555">усі панелі — вікно {span / 1e6:.0f} мс; час на дроті, '
             'логічний аналізатор Wokwi</text></svg>')
    (OUT / "button_dump_cmp3.svg").write_text("\n".join(o), encoding="utf-8")
    print("button_dump_cmp3:", [(fw, round((r - t) / 1e6, 3)) for fw, _, _, t, r, _ in rows])


if __name__ == "__main__":
    ao_timeline()
    button_dump_cmp3()
