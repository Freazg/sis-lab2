#!/usr/bin/env python3
"""
Автоматична перевірка правил залежностей між шарами прошивки (методичка ЛР2, п. 4.5).

Шари і дозволені #include (див. docs/architecture.md):

  App/       -> App/, Devices/, QP/C, стандартна бібліотека C (ЛР5); App/bsp.c — ще й FreeRTOS і Platform/
  Devices/   -> Devices/, стандартна бібліотека C
  Platform/  -> Platform/, Devices/ (лише інтерфейси шин), HAL/CMSIS, Core/Inc/main.h
  Rtos/      -> Rtos/, App/, Devices/, заголовки FreeRTOS (ЛР4)
  Core/      -> будь-що (composition root)

Заборонено, зокрема: App -> HAL / Platform / main.h; Devices -> HAL / Platform / App;
Platform -> App. Будь-яке порушення — ненульовий код виходу (ламає `make build` і CI).

Додатково (методичка ЛР5 §4.4): у файлах AO (App/*.c, крім bsp.c) немає API синхронізації і затримок FreeRTOS
та HAL_Delay — ті самі шаблони, що в grep методички.
"""
import pathlib
import re
import sys

FW = pathlib.Path(__file__).resolve().parent.parent / "firmware"
INCLUDE = re.compile(r'^\s*#\s*include\s*[<"]([^>"]+)[>"]', re.M)

STD = {
    "stdint.h", "stddef.h", "stdbool.h", "stdio.h", "stdlib.h", "string.h", "stdarg.h",
    "ctype.h", "limits.h", "math.h", "assert.h",
}


def headers_in(layer):
    return {p.name for p in (FW / layer).glob("*.h")}


LAYERS = {name: headers_in(name) for name in ("App", "Devices", "Platform", "Rtos")}
FREERTOS = {"FreeRTOS.h", "task.h", "queue.h", "semphr.h", "list.h", "portable.h", "stream_buffer.h",
            "event_groups.h", "timers.h"}
QP = {"qpc.h", "qp.h", "qp_port.h", "qsafe.h", "qequeue.h", "qmpool.h", "qp_config.h"}
CORE_INC = {p.name for p in (FW / "Core" / "Inc").glob("*.h")}
BSP = "bsp.c"  # ЛР5: єдиний файл App/, де дозволено FreeRTOS (методичка §4.1 п. 9)
PRINCIPLES = re.compile(r"xSemaphore|xQueue|vTaskDelay|TaskNotify|EventGroup|xTimer|HAL_Delay")
VENDOR = re.compile(r"^(stm32c0xx.*|core_cm0plus|cmsis_.*|system_stm32c0xx)\.h$")

RULES = {
    "App": lambda h: h in STD or h in LAYERS["App"] or h in LAYERS["Devices"] or h in QP,
    "Devices": lambda h: h in STD or h in LAYERS["Devices"],
    "Platform": lambda h: (h in STD or h in LAYERS["Platform"] or h in LAYERS["Devices"]
                           or VENDOR.match(h) is not None or h == "main.h"),
    "Rtos": lambda h: (h in STD or h in LAYERS["Rtos"] or h in LAYERS["App"] or h in LAYERS["Devices"]
                       or h in FREERTOS),
}

WHY = {
    "App": "AO не знають про HAL, плату, Platform/ і FreeRTOS (лише App/bsp.c)",
    "Devices": "драйвер залежить лише від інтерфейсів шин (Devices/bus.h)",
    "Platform": "адаптер плати не може залежати від прикладної логіки",
    "Rtos": "шар ОС не знає про HAL і плату: усе залізо — через app_hw_t",
}


def main():
    errors = []
    checked = 0
    for layer, allowed in RULES.items():
        for src in sorted((FW / layer).glob("*.[ch]")):
            checked += 1
            text = src.read_text(encoding="utf-8")
            for inc in INCLUDE.findall(text):
                name = pathlib.PurePosixPath(inc).name
                if layer == "App" and src.name == BSP and (name in FREERTOS or name == "platform.h"):
                    continue
                if not allowed(name):
                    errors.append(f"{src.relative_to(FW)}: #include \"{inc}\" — {WHY[layer]}")
            if layer == "App" and src.suffix == ".c" and src.name != BSP:
                for n, line in enumerate(text.splitlines(), 1):
                    code = line.split("/*")[0].split("//")[0]
                    if PRINCIPLES.search(code):
                        errors.append(f"{src.relative_to(FW)}:{n}: {line.strip()} — блокування або API FreeRTOS в AO (§4.4)")
    if errors:
        print("check_deps: ПОРУШЕННЯ правил залежностей:")
        for e in errors:
            print("  " + e)
        return 1
    print(f"check_deps: OK ({checked} файлів App/Devices/Platform/Rtos перевірено)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
