#!/usr/bin/env python3
"""
Пам'ять прошивки ЛР5 (QP/C поверх FreeRTOS), методичка ЛР5 §8.4 -> docs/metrics/memory-lr5.md.
Запуск у тулчейн-образі:
  docker run --rm -v "$PWD":/workspace -w /workspace stm32-build python3 tools/mem_report_lr5.py
Ядро, QP і власний код зібрано з LTO, тож об'єктні файли map-файла не показують, чий це код. Розклад — за
символами ELF і їхніми вихідними файлами (nm -S -l): Middlewares/qpc — QP, Middlewares/FreeRTOS — ядро тощо.
RAM — за складовими §8.4: структури AO, стеки, черги, пули, ядро, службові дані QF, стек переривань (MSP).
Виміряне використання стеків і MSP — з логів S3 (docs/metrics/runs-lr5/s3-p*.log).
"""
import collections
import pathlib
import re
import subprocess

ROOT = pathlib.Path(__file__).resolve().parent.parent
FW = ROOT / "firmware"
BUILD = "build-mem"
ELF = FW / BUILD / "firmware.elf"
OUT = ROOT / "docs" / "metrics" / "memory-lr5.md"
RUNS = ROOT / "docs" / "metrics" / "runs-lr5"

AO_STRUCT = {"l_ctrl": "Controller", "l_sensor": "Sensor", "l_servo": "Servo", "l_console": "Console", "l_traj": "Traj"}
DEFER = {"Controller": 4, "Sensor": 2, "Console": 12, "Traj": 4}  # QEvtPtr deferSto[] у структурах AO


def build():
    subprocess.run(["rm", "-rf", str(FW / BUILD)])
    out = subprocess.run(["make", "-C", "firmware", "all", "BOARD_TARGET=wokwi", f"BUILD_DIR={BUILD}", "GIT_HASH=mem"],
                         cwd=ROOT, capture_output=True, text=True).stdout
    return {reg: int(used) for reg, used in re.findall(r"(RAM|FLASH):\s+(\d+) B", out)}


def symbols():
    out = subprocess.run(["arm-none-eabi-nm", "-S", "-l", "-t", "d", str(ELF)], capture_output=True, text=True).stdout
    for line in out.splitlines():
        p = line.split(None, 4)
        if len(p) < 4 or not p[1].isdigit():
            continue
        yield p[3], int(p[1]), p[2].lower(), (p[4] if len(p) > 4 else "")


def owner(name, src):
    if "Middlewares/qpc" in src or re.match(r"Q(F|Active|Hsm|Msm|EQueue|MPool|TimeEvt|Evt|_)", name):
        return "QP/C"
    if "Middlewares/FreeRTOS" in src or (not src and re.match(r"(px|ux|x|pv|ul|uc)[A-Z]", name)):
        return "FreeRTOS"  # дані ядра без рядків у DWARF: pxReadyTasksLists, xTickCount, uxCurrentNumberOfTasks...
    if "Drivers/" in src or name.startswith(("HAL_", "h")) and not src:
        return "HAL/CMSIS"
    for d, k in (("App/", "App (AO, BSP)"), ("Devices/", "Devices"), ("Platform/", "Platform"), ("Core/", "Core")):
        if d in src:
            return k
    return "libgcc, startup, інше"


def ram_part(name):
    if name in AO_STRUCT:
        return "Структури AO (з StaticTask_t, StaticQueue_t, часовими подіями, чергами відкладених подій)"
    if name.endswith("Stk"):
        return "Стеки задач AO"
    if re.fullmatch(r"(traj|console|servo|sensor|ctrl)Q", name):
        return "Черги AO (вказівники на події)"
    if name in ("smallSto", "textSto"):
        return "Пули подій"
    if name.startswith(("idle_tcb", "idle_stack")):
        return "Задача простою (TCB і стек)"
    if name.startswith(("QF_", "QActive_", "QTimeEvt_")):
        return "Службові дані QF"
    if name == "g_meas" or name.startswith(("l_ao", "l_pool", "l_task", "l_stack", "tick_cost")):
        return "Вимірювання (g_meas, реєстр AO для qstat і tasks)"
    return None


def measured():
    """Найбільше використання стеків AO і MSP у сесіях S3 (stack, mem)."""
    used, msp = {}, None
    for p in sorted(RUNS.glob("s3-p[0-9].log")):
        t = p.read_text(errors="replace")
        for name, free, size in re.findall(r"STACK task=(\w+) free_min_words=(\d+) size_words=(\d+)", t):
            used[name] = (max(used.get(name, (0, 0))[0], int(size) - int(free)), int(size))
        for u, r in re.findall(r"STACK task=MSP used=(\d+) reserved=(\d+)", t):
            msp = (max(int(u), msp[0] if msp else 0), int(r))
    return used, msp


def main():
    reg = build()
    flash = collections.Counter()
    ram = collections.Counter()
    ram_owner = collections.Counter()
    rows = []
    for name, size, kind, src in symbols():
        if kind in "tTwWrR":
            flash[owner(name, src)] += size
        elif kind in "bBdD":
            part = ram_part(name)
            o = owner(name, src)
            if part is None:
                part = {"FreeRTOS": "Ядро FreeRTOS (списки задач, лічильники)", "QP/C": "Службові дані QF"}.get(
                    o, "Решта (HAL, драйвери, буфери UART)")
            ram[part] += size
            ram_owner[o] += size
            if name in AO_STRUCT:
                rows.append((AO_STRUCT[name], size))
    used, msp = measured()
    out = ["# Пам'ять прошивки ЛР5 (QP/C поверх FreeRTOS)", "",
           "Генерується `tools/mem_report_lr5.py` (збірка Wokwi, `-Os`, LTO для всього, крім порту ядра). Розклад — за "
           "символами ELF і їхніми вихідними файлами (`nm -S -l`): з LTO об'єктні файли map-файла авторства не показують.",
           "", "| Регіон | Використано | Ліміт |", "|---|---:|---:|",
           f"| FLASH | {reg.get('FLASH', '?')} Б | 32 768 Б |", f"| RAM | {reg.get('RAM', '?')} Б | 12 288 Б |", "",
           "## Флеш за складовими", "", "| Складова | Б |", "|---|---:|"]
    out += [f"| {k} | {v} |" for k, v in flash.most_common()]
    out += ["", "## RAM за складовими (§8.4)", "", "| Складова | Б |", "|---|---:|"]
    out += [f"| {k} | {v} |" for k, v in ram.most_common()]
    out += [f"| Черги відкладених подій (всередині структур AO) | {4 * sum(DEFER.values())} |",
            "| Таблиця підписників | 0 (публікація-підписка не використовується) |",
            "| Heap FreeRTOS | 0 (`configSUPPORT_DYNAMIC_ALLOCATION 0`) |"]
    if msp:
        out.append(f"| Стек переривань MSP | зарезервовано {msp[1]}, використано {msp[0]} (S3) |")
    out += ["", "Структури AO: " + ", ".join(f"{n} {s} Б" for n, s in sorted(rows, key=lambda r: -r[1])) + ".", ""]
    if used:
        out += ["## Стеки після S3", "", "| Задача | Використано, слів | Розмір, слів | Запас |", "|---|---:|---:|---:|"]
        out += [f"| {n} | {u} | {s} | {100 * (s - u) // s} % |" for n, (u, s) in used.items()]
        out.append("")
    OUT.write_text("\n".join(out), encoding="utf-8")
    print(f"written {OUT}: {reg}")


if __name__ == "__main__":
    main()
