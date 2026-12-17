#!/usr/bin/env python3
"""
Осцилограми I2C для звіту ЛР1 з вікон запису логічного аналізатора Wokwi
(docs/captures/pulseview/<name>.vcd, tools/pulseview_lr1.py) -> docs/screenshots/<name>.svg.
Байти й ACK/NACK — декодування sigrok-cli (декодер i2c), шкала — час на дроті.

  python3 tools/plot_i2c_lr1.py <name> "<заголовок>"
"""
import pathlib
import subprocess
import sys

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
from pulseview_lr1 import load_vcd  # noqa: E402

ROOT = pathlib.Path(__file__).resolve().parent.parent
DS = 10  # downsample: 1 відлік = 10 нс
COLORS = {"Start": "#15803d", "Start repeat": "#15803d", "Stop": "#b91c1c", "ACK": "#1d4ed8", "NACK": "#b45309"}


def annotations(vcd):
    cmd = ["sigrok-cli", "-I", f"vcd:downsample={DS}", "-i", str(vcd), "-P", "i2c:scl=SCL:sda=SDA",
           "-A", "i2c=start:repeat-start:stop:ack:nack:address-read:address-write:data-read:data-write",
           "--protocol-decoder-samplenum"]
    out = []
    for line in subprocess.run(cmd, capture_output=True, text=True).stdout.splitlines():
        span, _, text = line.partition(" i2c-1: ")
        a, b = (int(x) * DS for x in span.split("-"))
        out.append((a, b, text))
    return out


def main(name, title):
    vcd = ROOT / "docs" / "captures" / "pulseview" / f"{name}.vcd"
    sig = load_vcd(vcd)
    t1 = int([ln for ln in vcd.read_text().splitlines() if ln.startswith("#")][-1][1:])  # кінець вікна
    ann = annotations(vcd)
    W, left, right = 1200, 70, 20
    x = lambda t: left + t * (W - left - right) / t1  # noqa: E731
    rows = {"SCL": 150, "SDA": 230}
    h = 320
    o = [f'<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 {W} {h}" font-family="Arial" font-size="15">',
         f'<rect width="{W}" height="{h}" fill="white"/>',
         f'<text x="10" y="26" font-size="19" font-weight="bold">{title}</text>',
         '<text x="10" y="50" font-size="14" fill="#555">логічний аналізатор Wokwi (D0 = SCL/PB8, D1 = SDA/PB9),'
         ' декодування sigrok-cli 0.7.2, декодер i2c</text>']
    for n, y in rows.items():
        o.append(f'<text x="10" y="{y - 12}" font-weight="bold">{n}</text>')
        pts, lvl, prev = [], 1, 0
        for t, v in sig[n]:
            pts += [(prev, lvl), (t, lvl)]
            lvl, prev = v, t
        pts += [(prev, lvl), (t1, lvl)]
        path = " ".join(f"{x(t):.1f},{y - 30 * v}" for t, v in pts)
        o.append(f'<polyline points="{path}" fill="none" stroke="#111" stroke-width="1.3"/>')
    for a, b, text in ann:
        if text in ("Start", "Start repeat", "Stop", "ACK", "NACK"):
            lab = {"Start": "S", "Start repeat": "Sr", "Stop": "P", "ACK": "A", "NACK": "N"}[text]
            o.append(f'<text x="{x(a):.1f}" y="{rows["SDA"] + 26}" fill="{COLORS[text]}" font-size="13"'
                     f' font-weight="bold">{lab}</text>')
        elif ": " in text:
            kind, _, val = text.partition(": ")
            short = {"Address write": f"{val} W", "Address read": f"{val} R"}.get(kind, val)
            col = "#7c3aed" if kind.startswith("Address") else "#0f766e"
            o.append(f'<rect x="{x(a):.1f}" y="76" width="{max(x(b) - x(a), 2):.1f}" height="24" rx="4"'
                     f' fill="{col}" fill-opacity="0.15" stroke="{col}"/>')
            o.append(f'<text x="{(x(a) + x(b)) / 2:.1f}" y="93" text-anchor="middle" fill="{col}"'
                     f' font-weight="bold">0x{short}</text>')
    for k in range(6):
        t = t1 * k / 5
        o.append(f'<text x="{x(t):.1f}" y="{h - 12}" text-anchor="middle" fill="#555" font-size="13">'
                 f'{t / 1000:.0f} мкс</text>')
    o.append('</svg>')
    out = ROOT / "docs" / "screenshots" / f"{name}.svg"
    out.write_text("\n".join(o), encoding="utf-8")
    print(out.name, len(ann), "annotations")


if __name__ == "__main__":
    main(sys.argv[1], sys.argv[2])
