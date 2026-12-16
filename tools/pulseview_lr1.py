#!/usr/bin/env python3
"""
Вікна запису логічного аналізатора Wokwi для PulseView (ЛР1):
  docs/captures/pulseview/<name>.vcd — вікно [t0, t1] з повного VCD, час від 0;
  docs/captures/pulseview/<name>.pvs — сесія PulseView з декодером I2C (SCL, SDA).

  python3 tools/pulseview_lr1.py <повний.vcd> <name> <t0_ns> <t1_ns>
  pulseview -i docs/captures/pulseview/<name>.vcd -I vcd:downsample=10 -s docs/captures/pulseview/<name>.pvs

Межі вікна беруться з декодування sigrok-cli (--protocol-decoder-samplenum, 1 відлік = 50 нс
при downsample=50). Модель Wokwi змінює SDA в ту саму наносекунду, що й спад SCL;
такі зміни зсуваються на 100 нс (tHD;DAT), інакше PulseView показує хибні START/STOP
(так само, як у tools/pulseview_session.py гілок lab2+).
"""
import pathlib
import sys

HOLD_NS = 100


def load_vcd(path):
    ids, sig, t = {}, {}, 0
    for line in pathlib.Path(path).read_text().splitlines():
        line = line.strip()
        if line.startswith("$var"):
            p = line.split()
            ids[p[3]] = p[4]
            sig[p[4]] = []
        elif line.startswith("#"):
            t = int(line[1:])
        elif line[:1] in "01" and line[1:] in ids:
            ch = sig[ids[line[1:]]]
            v = int(line[0])
            if not ch or ch[-1][1] != v:
                ch.append((t, v))
    return sig


def level_at(ch, t):
    v = 1
    for tt, vv in ch:
        if tt > t:
            break
        v = vv
    return v


def write_vcd(path, sig, t0, t1):
    sig = {n: sig[n] for n in ("SCL", "SDA", "UART_TX", "BTN") if n in sig}
    scl_fall = {t for t, v in sig["SCL"] if v == 0}
    sig["SDA"] = [(t + HOLD_NS if t in scl_fall else t, v) for t, v in sig["SDA"]]
    names = list(sig)
    ids = {n: chr(33 + i) for i, n in enumerate(names)}
    out = ["$timescale 1ns $end", "$scope module logic $end"]
    out += [f"$var wire 1 {ids[n]} {n} $end" for n in names]
    out += ["$upscope $end", "$enddefinitions $end", "#0"]
    out += [f"{level_at(sig[n], t0)}{ids[n]}" for n in names]
    last = {}
    for n in names:
        for t, v in sig[n]:
            if t0 < t <= t1:
                last[(t, n)] = v
    cur = None
    for (t, n), v in sorted(last.items(), key=lambda kv: (kv[0][0], names.index(kv[0][1]))):
        if t != cur:
            out.append(f"#{t - t0}")
            cur = t
        out.append(f"{v}{ids[n]}")
    out.append(f"#{t1 - t0}")
    pathlib.Path(path).write_text("\n".join(out) + "\n")


PVS = """[General]
decode_signals=1
views=1
meta_objs=0

[decode_signal0]
name=I2C
enabled=true
decoders=1
channels=2

[decode_signal0/decoder0]
id=i2c
visible=true
options=0

[decode_signal0/channel0]
name=scl
initial_pin_state=2
assigned_signal_name=SCL

[decode_signal0/channel1]
name=sda
initial_pin_state=2
assigned_signal_name=SDA
"""

if __name__ == "__main__":
    src, name, t0, t1 = sys.argv[1], sys.argv[2], int(sys.argv[3]), int(sys.argv[4])
    out = pathlib.Path(__file__).resolve().parent.parent / "docs" / "captures" / "pulseview"
    out.mkdir(parents=True, exist_ok=True)
    write_vcd(out / f"{name}.vcd", load_vcd(src), t0, t1)
    (out / f"{name}.pvs").write_text(PVS)
    print(name, (t1 - t0) / 1e3, "us")
