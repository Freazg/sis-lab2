<div class="title-page">

<p class="center">МІНІСТЕРСТВО ОСВІТИ І НАУКИ УКРАЇНИ<br>
НАЦІОНАЛЬНИЙ ТЕХНІЧНИЙ УНІВЕРСИТЕТ УКРАЇНИ<br>
«КИЇВСЬКИЙ ПОЛІТЕХНІЧНИЙ ІНСТИТУТ імені ІГОРЯ СІКОРСЬКОГО»<br>
Кафедра обчислювальної техніки</p>

<br><br><br>

<p class="center"><b>ЗВІТ</b><br>
з лабораторної роботи №1<br>
з дисципліни «Системне програмування вбудованих систем»</p>

<p class="center"><b>«Налаштування середовища розробки та bring-up STM32-платформи»</b></p>

<p class="center">Тема проєкту: Motion-Mirroring Teleoperator (№6, Додаток A)<br>Форма виконання: B (Wokwi), індивідуально</p>

<br><br><br>

<p class="right">Виконав:<br>студент групи ІО-31<br><b>Сас Євгеній Олександрович</b></p>

<p class="right">Перевірив:<br>Гордієнко Нікіта Юрійович</p>

<br><br>

<p class="center">Київ — 2026</p>

</div>

<div class="page-break"></div>

## Зміст

1. Мета лабораторної
2. Розподіл обов'язків
3. Процес виконання
    - 3.1 Конфігурація стенда
    - 3.2 Відхилення від методички
    - 3.3 Кроки 1–8
    - 3.4 Результат bring-up: вивід і перевірка шини
    - 3.5 Журнал
    - 3.6 Проблеми та їх вирішення
4. Висновок
5. Матеріали та посилання
6. Відеозвіт
7. PRD

## 1. Мета лабораторної

На старті я розумів мету так: поставити тулчейн і побачити `hello` по UART. Наприкінці вона уточнилась до п'яти перевірюваних результатів.

1. **Відтворювана збірка.** Прошивка збирається однією командою `make build` у Docker-образі. Дві чисті збірки дають побайтно однаковий `firmware.bin`, тобто той самий SHA-256.
2. **Конфігурація з CubeMX.** Піни, тактування й ініціалізація периферії описані у `firmware/firmware.ioc`. Код `MX_*_Init()` збігається з тим, що генерує CubeMX.
3. **Bring-up на STM32 HAL з компонентами пулу форми B.** Задіяно UART (UART Logger), I²C (MPU-6050, LCD1602), ADC (потенціометр) і GPIO (кнопка, LED). Кожна ініціалізація звітує `HAL_OK`. MPU-6050 відповідає `WHO_AM_I = 0x68`, LCD показує дані. Шина I²C перевірена записом логічного аналізатора.
4. **Розуміння апаратної частини.** Які піни й alternate functions має MCU і з якої сторінки datasheet береться кожне значення.
5. **PRD продукту.** Motion-Mirroring Teleoperator (тема 6): вимірювані вимоги й план тестування.

Найважливіше уточнення з'явилось під час роботи: мало, щоб код компілювався й «мав би працювати». Перший автоматичний прогін показав, що у Wokwi I²C після скану не працює (проблеми 9–11). Тому кожне твердження звіту тепер має лог або запис шини.

## 2. Розподіл обов'язків

Робота індивідуальна, тож таблиця не потрібна (п. 4.2 методички). Усі коміти зроблено з одного облікового запису.

## 3. Процес виконання

### 3.1 Конфігурація стенда

| Що | Значення |
|---|---|
| Форма | B — Wokwi for VS Code (Community License) і Wokwi CLI 0.28.1 для автоматичних прогонів |
| Плата / MCU | NUCLEO-C031C6 / STM32C031C6T6: Cortex-M0+, 48 MHz, 32 KB Flash, 12 KB RAM |
| Тулчейн | Docker `ubuntu:22.04` + `gcc-arm-none-eabi` 10.3 + newlib-nano + srecord (`docker/Dockerfile` дослівно з методички) |
| HAL | STM32CubeC0 HAL 1.4.1 (ST GitHub `stm32c0xx-hal-driver`), та сама версія, що у CubeMX-пакеті `STM32Cube FW_C0 V1.4.1` |
| CubeMX | STM32CubeMX 6.19.0 (macOS), проєкт `firmware/firmware.ioc` |
| Компоненти у Wokwi | MPU-6050 (I²C), LCD1602 (I²C), Potentiometer (ADC), Push button (GPIO), UART Logger, Logic Analyzer — усі з пулу п. 2.2 |
| Пам'ять | Flash 30 288 B / 32 KB (92,4 %), RAM 2 040 B / 12 KB (16,6 %), `-Os` |
| Відтворюваність | дві чисті збірки коміту `1aa448d`: SHA-256 `firmware.bin` = `513c7fe3…a25044c` обидва рази |

### 3.2 Відхилення від методички

| Методичка | Як зроблено | Чому інакше не можна |
|---|---|---|
| Плата NUCLEO-F411RE / F446RE, `-mcpu=cortex-m4 -mfpu=fpv4-sp-d16` | NUCLEO-C031C6, `-mcpu=cortex-m0plus` без FPU | Wokwi симулює лише STM32C031C6, STM32L031K6 і STM32F103C8 ([10]). Cortex-M4 серед них немає. Прапорці компілятора визначаються ядром MCU |
| CubeMX: «потрібна реєстрація ST» | Той самий архів `stm32cube_mx_v6190-mac.zip` (669 МБ) і пакет `stm32cube_fw_c0_v140/141.zip` взято з сервера ST `sw-center.st.com`. З цього сервера оновлюється сам CubeMX | Не відхилення від інструмента: CubeMX офіційний, версія 6.19.0. Відрізняється лише шлях завантаження: кнопка на st.com вимагає входу в myST |
| Saleae / PulseView для перегляду запису | Логічний аналізатор Wokwi → VCD → декодер `i2c` у sigrok-cli 0.7.2 → рисунки з `tools/plot_i2c_lr1.py`. Вікна запису і сесії PulseView теж лежать у `docs/captures/pulseview/` | PulseView 0.4.2 на цьому Mac пише «No decoders», а PulseView-nightly не стартує: бракує `/usr/local/opt/python@3.12` (dyld). Декодер той самий (libsigrokdecode), змінився лише засіб показу |
| Приватний репозиторій, викладач як reviewer | Репозиторій `Freazg/sis-lab2` відкритий | Відкрито з ЛР3, щоб викладач бачив код і історію за посиланням без запрошення |

### 3.3 Кроки 1–8

Посилання на коміти ведуть у [github.com/Freazg/sis-lab2](https://github.com/Freazg/sis-lab2).

**Крок 1 — build-система** ([f33ef8d](https://github.com/Freazg/sis-lab2/commit/f33ef8d)).
`docker/Dockerfile` дослівно з методички. Кореневий `Makefile` запускає `make -C firmware all` у контейнері з `--user $(id -u):$(id -g)`. Цілі: `image`, `build`, `clean`, `sim` (Wokwi CLI), `check` (сценарій bring-up), `flash` (форма B — перезапуск симулятора), `flash-hw` (`st-flash`), `monitor` (`picocom`).

**Крок 2 — скелет проєкту і CubeMX** ([e5f7f44](https://github.com/Freazg/sis-lab2/commit/e5f7f44), [e3be9b4](https://github.com/Freazg/sis-lab2/commit/e3be9b4), [9d6f3a0](https://github.com/Freazg/sis-lab2/commit/9d6f3a0), [bda4902](https://github.com/Freazg/sis-lab2/commit/bda4902)).

- Дерево `firmware/` має структуру проєкту CubeMX: `Core/{Inc,Src}`, `Drivers/`, `startup_stm32c031xx.s`, лінкер-скрипт, GNU `Makefile`, `firmware.ioc`.
- Проєкт у CubeMX створено на шаблоні плати NUCLEO-C031C6. Увімкнено USART2 (PA2/PA3, VCP), I2C1 Standard mode 100 kHz (PB8/PB9) з перериванням, ADC1 IN0 (PA0), LED (PA5), кнопку B1 (PC13, pull-up). SYSCLK = HSI48 / 1 = 48 MHz, toolchain — Makefile. `.ioc` зберіг сам CubeMX (`MxCube.Version=6.19.0`).
- Код з **Generate Code** (командний режим CubeMX, у копію проєкту) порівняно з `main.c`. Тактування, I2C1, USART2, GPIO і NVIC збіглись. Розбіжностей було три, всі усунуто:
    - Timing I²C (проблема 13);
    - режим секвенсера ADC: `ADC_SCAN_SEQ_FIXED` і `ADC_RANK_CHANNEL_NUMBER`;
    - обробник `I2C1_IRQHandler`: ER *або* EV.

![CubeMX: Pinout & Configuration (I2C1 вибрано, Timing 0x10805D88)](screenshots/cubemx-pinout.png)

![CubeMX: Clock Configuration — HSI48 → SYSCLK 48 MHz, AHB/APB /1, I2C1 і ADC від 48 MHz](screenshots/cubemx-clock.png)

**Крок 3 — «прошивка» в Wokwi** ([d76f251](https://github.com/Freazg/sis-lab2/commit/d76f251), [0eedaef](https://github.com/Freazg/sis-lab2/commit/0eedaef), [0403435](https://github.com/Freazg/sis-lab2/commit/0403435)).

- `wokwi.toml` вказує на `firmware/build/firmware.{hex,elf}`. «Прошивка» означає перезапуск симулятора з новим ELF.
- `diagram.json` містить плату й лише компоненти з пулу методички.
- UART Logger (`$serialMonitor`) підключено до PA2/PA3: USART2 — це ST-Link VCP на Nucleo.
- Логічний аналізатор: D0 = SCL, D1 = SDA, D2 = UART TX, D3 = B1.

**Крок 4 — перша відповідь по UART** ([ba21b7f](https://github.com/Freazg/sis-lab2/commit/ba21b7f)).
`_write()` у `Core/Src/syscalls.c` перенаправляє `printf` у `HAL_UART_Transmit(&huart2, …)`. Після старту видно банер, звіт ініціалізації і рядки `tick 1`, `tick 2`, `tick 3` щосекунди: `t=2360, 3360, 4360 ms`, рівно 1000 мс між рядками (рис. нижче і лог у 3.4).

![Wokwi у VS Code: звіт ініціалізації і tick щосекунди; LCD показує нахил і потенціометр](screenshots/wokwi-uart.png)

**Крок 5 — дослідження компонентів** ([1938a6b](https://github.com/Freazg/sis-lab2/commit/1938a6b), [0eedaef](https://github.com/Freazg/sis-lab2/commit/0eedaef), [1aa448d](https://github.com/Freazg/sis-lab2/commit/1aa448d)).
[hardware-components.md](hardware-components.md) описує кожен компонент: інтерфейс, адресу, живлення, регістри ідентифікації й запуску, струм, розводку. Кожен рядок має посилання на розділ і сторінку datasheet. Сторінки звірено з PDF: PS-MPU-6000A-00 rev 3.4, RM-MPU-6000A-00 rev 4.2, HD44780U, DS13867, RM0490, UM2953. Окремо наведено таблицю пінів з alternate functions.

**Крок 6 — ініціалізація інтерфейсів і перевірка шин** ([ba21b7f](https://github.com/Freazg/sis-lab2/commit/ba21b7f), [0403435](https://github.com/Freazg/sis-lab2/commit/0403435), [bda4902](https://github.com/Freazg/sis-lab2/commit/bda4902)).
Кожна `MX_*_Init()` повертає `HAL_StatusTypeDef`, а `main()` друкує `[ OK ]` або `[FAIL] → HAL_ERROR/BUSY/TIMEOUT`. Що перевірено:

- **I²C.** Скан `HAL_I2C_IsDeviceReady()` по 0x08–0x77 знаходить `0x27` (LCD1602) і `0x68` (MPU-6050). Далі зчитується `WHO_AM_I` (0x75) = 0x68 і записується `PWR_MGMT_1` = 0x00 з контрольним читанням. Логічний аналізатор показує справжні такти SCL під час кожного обміну (3.4).
- **ADC.** Потенціометр 0…4095. Позиція 0,75 дає 3071 = 0,75 × 4095.
- **GPIO.** Натискання B1 друкує `[B1] HOLD` / `[B1] LIVE` і перемикає LED LD4.
- **Автоматична перевірка.** `make check` проганяє сценарій `test/bringup.yaml` у Wokwi CLI: чекає `WHO_AM_I`, крутить потенціометр, нахиляє MPU-6050, натискає B1. Останній прогін: «Scenario completed successfully», лог [`docs/captures/lr1-check.serial.log`](captures/lr1-check.serial.log).

**Крок 7 — тема і PRD** ([9402697](https://github.com/Freazg/sis-lab2/commit/9402697), [0eedaef](https://github.com/Freazg/sis-lab2/commit/0eedaef)).
Обрано тему №6, Motion-Mirroring Teleoperator. Обладнання в PRD рівно те, що в списку теми в Додатку A. [PRD.md](PRD.md) містить 11 функціональних вимог з числами (латентність ≤ 50 мс, fusion 200 Hz, запис ≥ 60 с), датчики з альтернативами і тест для кожної FR.

**Крок 8 — репозиторій.** [github.com/Freazg/sis-lab2](https://github.com/Freazg/sis-lab2), гілка `lab1`, тег `lab1`. Структура відповідає п. 8.4: `docker/`, `firmware/`, `docs/PRD.md`, `docs/hardware-components.md`, `docs/report.md`, `docs/screenshots/`, `Makefile`, `README.md`, `.gitignore`. Здача — pull request `lab1 → main`.

### 3.4 Результат bring-up: вивід і перевірка шини

Вивід Wokwi UART Logger після старту (коміт `1aa448d`, той самий текст у Serial Monitor VS Code на рисунку вище):

```
==== LR1 bring-up: NUCLEO-C031C6 (STM32C031C6, Cortex-M0+) ====
HAL v1.4.1, SYSCLK = 48000000 Hz
[ OK ] SystemClock 48MHz
[ OK ] GPIO (LED, B1)
[ OK ] USART2 115200 8N1
[ OK ] I2C1 100 kHz
[ OK ] ADC1 IN0 12-bit
I2C1 scan: 0x27 0x68  (2 device(s))
MPU-6050: WHO_AM_I = 0x68 (match)
MPU-6050: PWR_MGMT_1 <- 0x00, read back 0x00 (awake)
[ OK ] LCD1602 @0x27 init
Ready. B1 -> LIVE/HOLD.

tick 1 | t=2360 ms | pot=2050 | acc=     0      0  16384 | pitch=  +0 roll=  +0 | LIVE
tick 2 | t=3360 ms | pot=3071 | acc= -8192      0  14254 | pitch= +30 roll=  +0 | LIVE
tick 3 | t=4360 ms | pot=3071 | acc= -8192      0  14254 | pitch= +30 roll=  +0 | LIVE
[B1] HOLD
tick 4 | t=5360 ms | pot=3071 | acc= -8192      0  14254 | pitch= +30 roll=  +0 | HOLD
```

Значення звірено з тим, що задавав сценарій.

| Вхід | Очікувано | Отримано |
|---|---|---|
| Потенціометр 0,75 | 0,75 × 4095 = 3071 | `pot=3071` |
| MPU-6050 accelX = −0,5 g, accelZ = 0,87 g | −0,5 × 16384 = −8192; 0,87 × 16384 = 14254 | `acc= -8192 0 14254` |
| Нахил | atan2(0,5; 0,87) = 29,9° | `pitch= +30` |
| Ручний прогін у VS Code: −0,5 g / +0,3 g / 1 g | pitch = atan2(0,5; √1,09) = 25,6°, roll = atan2(0,3; 1) = 16,7° | `pitch= +26 roll= +17` (рисунок нижче) |
| B1 у HOLD | показ заморожено | `pot= 620` тримається, поки потенціометр крутять; після `[B1] LIVE` — `pot=3366` |

![Wokwi: режим HOLD — на LCD «H», значення заморожені](screenshots/wokwi-hold.png)

Перевірка шини I²C логічним аналізатором Wokwi (декодер `i2c` у sigrok-cli; вікна запису — у `docs/captures/pulseview/`):

![Після виправлення: WHO_AM_I](screenshots/lr1-mpu-whoami.svg)

![Після виправлення: запис PWR_MGMT_1 одним обміном і контрольне читання](screenshots/lr1-mpu-wake.svg)

SCL у моделі має період рівно 10,0 мкс (медіана високого рівня 5,0 мкс) на всіх 56 356 періодах запису `make check` (мін. = макс. = 10 000 нс). Тобто модель дає 100 kHz незалежно від регістра TIMINGR (проблема 13).

### 3.5 Журнал

| Дата | Що зроблено |
|---|---|
| 08.10.2026 | Прочитано методичку. Встановлено, що Wokwi не симулює F4, обрано NUCLEO-C031C6. Зібрано Docker-образ, підключено HAL/CMSIS для C0 ([f33ef8d](https://github.com/Freazg/sis-lab2/commit/f33ef8d), [e5f7f44](https://github.com/Freazg/sis-lab2/commit/e5f7f44)) |
| 08.10.2026 | Ініціалізація периферії зі звітом `HAL_OK`, перша збірка, схема Wokwi, документація компонентів, PRD |
| 09.10.2026 | Набір компонентів у Wokwi приведено точно до пулу методички: прибрано серво і SPI-флеш, додано LCD1602 ([0eedaef](https://github.com/Freazg/sis-lab2/commit/0eedaef)) |
| 16.12.2026 | Перший автоматичний прогін (`test/bringup.yaml`) показав, що I²C після скану не працює. Знайдено й виправлено три особливості моделі I²C (проблеми 9–11), `make sim` більше не зависає (проблема 12) ([0403435](https://github.com/Freazg/sis-lab2/commit/0403435)) |
| 16.12.2026 | CubeMX 6.19.0: створено і збережено `firmware.ioc`, скріншоти Pinout/Clock, Generate Code, прошивку приведено до згенерованого коду, Timing I²C від CubeMX ([9d6f3a0](https://github.com/Freazg/sis-lab2/commit/9d6f3a0), [bda4902](https://github.com/Freazg/sis-lab2/commit/bda4902)) |
| 16.12.2026 | Записи логічного аналізатора «до/після», скріншоти Wokwi, сторінки datasheet у hardware-components.md, звіт, відео ([3e90f4d](https://github.com/Freazg/sis-lab2/commit/3e90f4d), [1aa448d](https://github.com/Freazg/sis-lab2/commit/1aa448d)) |

### 3.6 Проблеми та їх вирішення

### Проблема 1: обрана плата не запускається в симуляторі

- **Симптом.** Методичка дає NUCLEO-F411RE/F446RE, але в бібліотеці частин Wokwi таких плат немає.
- **Причина.** Wokwi симулює лише три STM32: C031C6, L031K6 і F103C8 (Blue Pill) [10]. Ядра Cortex-M4 серед них немає.
- **Рішення.** Обрано NUCLEO-C031C6, єдину Nucleo-64 у Wokwi: ST-Link VCP на USART2 (PA2/PA3), LED на PA5, кнопка на PC13. Тулчейн перенастроєно на `-mcpu=cortex-m0plus` без FPU, підключено STM32C0 HAL ([e5f7f44](https://github.com/Freazg/sis-lab2/commit/e5f7f44), [e3be9b4](https://github.com/Freazg/sis-lab2/commit/e3be9b4)).

### Проблема 2: у схемі були компоненти поза пулом форми B

- **Симптом.** Перша версія схеми містила 2 серво (TIM3 PWM) і SPI-флеш W25Q64 з обладнання теми 6. У пулі Wokwi для форми B (п. 2.2) їх немає.
- **Причина.** Обладнання теми з Додатку A змішали з пулом компонентів форми B.
- **Рішення.** Лишено лише компоненти пулу, як у прикладі мінімуму з методички: MPU-6050 (I²C) + Potentiometer (ADC) + Push button (GPIO) + LCD1602 (I²C). Додано драйвер LCD1602 через PCF8574, модулі HAL TIM і SPI вимкнено ([0eedaef](https://github.com/Freazg/sis-lab2/commit/0eedaef)). Обладнання теми 6 лишилось лише в PRD.

### Проблема 3: неправильна розводка Arduino-роз'єму в документації

- **Симптом.** У першій версії `hardware-components.md` VCP був позначений як D0/D1, як на більшості F4 Nucleo.
- **Причина.** На NUCLEO-C031C6 D0/D1 — це PB7/PB6 (USART1), а USART2 на PA2/PA3 виведено лише на ST-Link VCP. Знайдено звіркою з `board.json` плати у Wokwi [12].
- **Рішення.** Таблицю виправлено ([1938a6b](https://github.com/Freazg/sis-lab2/commit/1938a6b)). Висновок: не переносити розводку між серіями STM32 «з пам'яті».

### Проблема 4: прошивка займає майже всю Flash

- **Симптом.** Перша збірка з `-Og` займала 29 132 B з 32 KB (88,9 %).
- **Причина.** У C031 лише 32 KB. Найбільше займають `printf` з newlib-nano (`_vfprintf_r`, `_printf_i`, `__sfvwrite_r`, ≈ 2 KB) і програмна арифметика float, бо Cortex-M0+ не має FPU (`__aeabi_f*`, `atanf`, ≈ 2,5 KB). Знайдено через `arm-none-eabi-nm --size-sort`.
- **Рішення.** `-Og` замінено на `-Os` ([e3be9b4](https://github.com/Freazg/sis-lab2/commit/e3be9b4)): 26 032 B. Після виправлень I²C (проблема 11) обробник переривань HAL I2C додав 4,4 KB, тепер 30 288 B (92,4 %). Для ЛР1 цього вистачає. Обробник переривань — ціна запису без preload у моделі (проблема 11).

### Проблема 5: Docker встановлений, але образ не збирається

- **Симптом.** `docker --version` працював, а `docker info` і будь-який `docker build`/`run` — ні: немає з'єднання з демоном.
- **Причина.** Docker Desktop на macOS встановлений, але не запущений: CLI є, а VM з демоном немає.
- **Рішення.** `open -a Docker` і дочекатися, поки відпрацює `docker info`. Перевірка `docker info` стоїть у README першим кроком ([8d77e44](https://github.com/Freazg/sis-lab2/commit/8d77e44)).

### Проблема 6: попередження `-Wformat-truncation` для рядка LCD

- **Симптом.** `warning: '  ' directive output may be truncated writing 2 bytes into a region of size between 1 and 3` у `snprintf` для другого рядка LCD (16 символів).
- **Причина.** Значення ADC зберігалось у `uint16_t`. Компілятор допускав до 5 цифр для `%4u` і до 6 цифр для відсотків, і тоді рядок не влазив би в 16 символів.
- **Рішення.** Діапазон обмежено явно: `raw = pot & 0x0FFF` (12-бітний ADC) і `pct ≤ 100`. Збірка без жодного warning ([0eedaef](https://github.com/Freazg/sis-lab2/commit/0eedaef)).

### Проблема 7: гіпотеза «без `setvbuf` printf нічого не виведе» — спростовано

- **Що очікували.** З `-specs=nosys.specs` функція `_fstat()` повертає помилку. Тоді newlib мала б не вважати stdout терміналом і буферизувати його повністю (BUFSIZ). Тому в чернетці одразу після `MX_USART2_UART_Init()` стоїть `setvbuf(stdout, NULL, _IONBF, 0)`.
- **Дослід 16.12.2026.** Рядок закоментовано, прогнано той самий сценарій. Вивід з'являється так само, частинами в момент кожного `printf`, і сценарій дочекався `tick 3` ([`docs/captures/lr1-no-setvbuf.serial.log`](captures/lr1-no-setvbuf.serial.log)).
- **Висновок.** У newlib-nano з Ubuntu 22.04 stdout тут не буферизується на BUFSIZ. Точне місце в коді newlib я не з'ясовував. `setvbuf` лишено як явну гарантію: без нього поведінка залежала б від збірки бібліотеки.

### Проблема 8 (попереджена): артефакти збірки належали б root

- **Причина.** Контейнер за замовчуванням працює від root, тож `firmware/build/` на хості не видалявся б без `sudo`.
- **Рішення.** `--user $(id -u):$(id -g)` у `DOCKER_RUN` ([f33ef8d](https://github.com/Freazg/sis-lab2/commit/f33ef8d)). Перевірено: `ls -la firmware/build/firmware.bin` показує власника `yevhenii:staff`, тобто поточного користувача.

### Проблема 9 (sim): `HAL_I2C_Mem_Read` зависає після номера регістра

- **Симптом.** Перший прогін сценарію: скан знаходить `0x27 0x68`, але далі `MPU-6050: no ACK at 0x68`, `[FAIL] LCD1602 @0x27 init → HAL_ERROR`, а прискорення нульові ([`lr1-0-before.serial.log`](captures/lr1-0-before.serial.log)). Чернетка цього не бачила: замість реального виводу в ній стояв блок «Очікуваний вивід».
- **Причина.** На шині видно `S 68 W ACK 75 ACK`, після чого тиша ([`lr1-0-before.i2c.txt`](captures/lr1-0-before.i2c.txt), рисунок нижче). `HAL_I2C_Mem_Read` після номера регістра робить repeated START, а модель I²C STM32C0 у Wokwi його не генерує. HAL чекає до таймауту, і контролер лишається зайнятим. Те саме я знайшов у ЛР2 (аномалія A2), але туди її не переніс. Друкований текст «no ACK» теж був неточний: насправді це таймаут.
- **Рішення.** Читання регістрів через `HAL_I2C_Master_Transmit` (номер регістра) + STOP + `HAL_I2C_Master_Receive`. Модель MPU-6050 зберігає номер регістра після STOP: `WHO_AM_I` = 0x68 і дані акселерометра збігаються з заданими (3.4). Datasheet описує читання лише з repeated START [7, розд. 9.3, стор. 36] і про STOP нічого не каже. Тому на справжній платі цей шлях не гарантований: там слід повернути `HAL_I2C_Mem_Read`, що на кристалі не перевірено. При помилці друкується справжній `HAL_status` і `ErrorCode` ([0403435](https://github.com/Freazg/sis-lab2/commit/0403435)).

![До виправлення: після 0x75 шина мовчить](screenshots/lr1-before-memread-hang.svg)

### Проблема 10 (sim): після читання будь-який запис зупиняється

- **Симптом.** Після виправлення 9 `WHO_AM_I` читався, але наступний запис (`PWR_MGMT_1`, LCD) зупинявся після першого байта.
- **Причина.** Після читання модель лишає TXIS = 1, а HAL пише перший байт у TXDR ще до адресної фази. Дослід: без скидання прапорців запис дає на шині `68 W 6B ACK` і тишу, а симуляція більше нічого не друкує ([`lr1-3-no-flag-reset.i2c.txt`](captures/lr1-3-no-flag-reset.i2c.txt)).
- **Рішення.** Перед кожним записом викликається `i2c_clear_flags()`: PE = 0 на кілька тактів APB, потім PE = 1. Це програмне скидання I2C з RM0490 [2]. На кристалі при вільній шині воно лише очищає ISR. Зроблено макросами HAL `__HAL_I2C_DISABLE/ENABLE` ([0403435](https://github.com/Freazg/sis-lab2/commit/0403435)).

### Проблема 11 (sim): запис кількох байтів одним обміном

- **Симптом.** Різні функції HAL ламаються по-різному:
    - `HAL_I2C_Mem_Write` дає `68 W 6B ACK` без байта даних і без STOP ([`lr1-1-memwrite.i2c.txt`](captures/lr1-1-memwrite.i2c.txt)), після чого шина лишається BUSY, і падає ініціалізація LCD;
    - двобайтний `HAL_I2C_Master_Transmit {0x6B, 0x00}` дає `68 W 6B ACK Stop`, тобто другий байт губиться ([`lr1-2-transmit2.i2c.txt`](captures/lr1-2-transmit2.i2c.txt)).
- **Причина.** Дві різні особливості моделі:
    - `Mem_Write` використовує режим RELOAD, а модель не виставляє TCR;
    - `Master_Transmit` у HAL C0 1.4.1 кладе перший байт у TXDR до START («Preload TX register», `stm32c0xx_hal_i2c.c`), і модель після цього не виставляє TXIS для другого байта.
- **Рішення.** Регістри пишуться через `HAL_I2C_Master_Seq_Transmit_IT(…, I2C_OTHER_AND_LAST_FRAME)`. Ця функція не робить preload (у вихідному коді HAL preload є лише для `FIRST_FRAME`): START, NBYTES = 2, AUTOEND, а кожен байт пише обробник переривання по TXIS. На шині тепер `68 W 6B 00 Stop`, контрольне читання дає `0x00`. Додано `I2C1_IRQHandler` і NVIC, як у коді CubeMX. Байти LCD (PCF8574) йдуть однобайтними обмінами ([0403435](https://github.com/Freazg/sis-lab2/commit/0403435)).

### Проблема 12 (sim): `make sim` зависав

- **Симптом.** `wokwi-cli` без сценарію друкував «Simulation is paused until gdb connects» і висів до тайм-ауту, без жодного байта виводу.
- **Причина.** `gdbServerPort = 3333` у `wokwi.toml`: з ним CLI чекає підключення GDB. Зі сценарієм симуляція стартувала, тому цього не помітили.
- **Рішення.** `gdbServerPort` прибрано, в коментарі описано, як налагоджувати у VS Code (`Start Simulator and Wait for Debugger`). `make sim` знову проходить: «Expected text found: tick 3» ([0403435](https://github.com/Freazg/sis-lab2/commit/0403435)).

### Проблема 13: вручну розрахований Timing I²C перевищував 100 kHz

- **Симптом.** CubeMX для I2CCLK = 48 MHz, Standard mode 100 kHz, rise/fall 100 нс розрахував `Timing = 0x10805D88`. У прошивці стояло вручну розраховане `0xB0420F13`.
- **Причина.** Розрахунок за формулою з RM0490: t<sub>SCL</sub> = t<sub>SYNC1</sub> + t<sub>SYNC2</sub> + (SCLL+1 + SCLH+1) · t<sub>PRESC</sub>.

    | TIMINGR | PRESC | SCLL+SCLH | (SCLL+1 + SCLH+1) · t<sub>PRESC</sub> | f<sub>SCL</sub> з t<sub>SYNC</sub> ≈ 0,2–0,6 мкс |
    |---|---|---|---|---|
    | `0xB0420F13` (вручну) | 11 → 250 нс | 0x13 + 0x0F | 36 · 250 нс = 9,0 мкс | ≈ 104–109 kHz, понад межу Standard mode (100 kHz) |
    | `0x10805D88` (CubeMX) | 1 → 41,7 нс | 0x88 + 0x5D | 231 · 41,7 нс = 9,63 мкс | ≈ 98–102 kHz |

    У симуляторі цього не видно: модель TIMINGR не враховує, SCL там завжди рівно 10,0 мкс (3.4). На справжній платі не перевірено.

- **Рішення.** Прийнято значення CubeMX. Після зміни `make check` проходить ([9d6f3a0](https://github.com/Freazg/sis-lab2/commit/9d6f3a0)).

### Проблема 14: інструменти — CubeMX і PulseView

- **Симптом.**
    - Кнопка Get Software на st.com вимагає входу в myST.
    - Перший запуск CubeMX показав «The software packs database has not been built: the IOC cannot be correctly loaded».
    - PulseView 0.4.2 пише «No decoders», PulseView-nightly не стартує (dyld: немає `python@3.12`).
- **Причина.**
    - CubeMX при першому запуску ще будував базу пакетів.
    - Збірки PulseView для macOS тягнуть Python з Homebrew для Intel (`/usr/local/opt`), якого на цьому Mac немає.
- **Рішення.**
    - Архіви CubeMX 6.19.0 і STM32Cube FW_C0 1.4.0/1.4.1 взято з `sw-center.st.com`: це сервер ST, з якого оновлюється сам CubeMX. Розпаковано, CubeMX перезапущено після побудови бази, після цього `.ioc` відкрився.
    - Декодування I²C — через `sigrok-cli` (той самий libsigrokdecode), рисунки — `tools/plot_i2c_lr1.py`.

## 4. Висновок

Що я зрозумів конкретно:

- **Тактування в HAL.** `HAL_RCC_OscConfig()` вмикає HSI48 з дільником HSIDIV. `HAL_RCC_ClockConfig()` перемикає SYSCLK і разом з ним виставляє 1 wait state флешу (`FLASH_LATENCY_1`), без якого при 48 MHz CPU читав би флеш неправильно. CubeMX згенерував ту саму послідовність.
- **MSP-шар.** `HAL_xxx_Init()` викликає `HAL_xxx_MspInit()`, і саме там вмикається тактування периферії, налаштовуються піни з AF і NVIC.
- **TIMINGR I²C.** Його рахують з урахуванням t<sub>SYNC</sub>, rise/fall і аналогового фільтра. Ручний розрахунок «впритул» до 100 kHz дав ≈ 104–109 kHz, а CubeMX це враховує.
- **Шина в HAL.** Одна функція HAL — це певна послідовність на шині. `Mem_Read` дає repeated START, `Mem_Write` — режим RELOAD, `Master_Transmit` — preload TXDR. Щоб розібратись, чому не працює, треба дивитися на шину, а не на код.
- **Симулятор не дорівнює кристалу.** Модель I²C STM32C0 у Wokwi не підтримує repeated START, RELOAD і preload TXDR, а TIMINGR ігнорує. Тому висновки про таймінги з симулятора позначаю як «у моделі». Лише автоматичний сценарій показав, що чернетка, яка «мала б працювати», не працювала.

Куди рухаюсь у ЛР2: драйвер MPU-6050 з калібруванням, таймер 200 Hz для fusion, комплементарний фільтр (FR-01, FR-02, FR-05), і шар доступу до шини, який ізолює особливості моделі від драйверів.

Що зробив би інакше:

- одразу написав би сценарій перевірки (`make check`), а не опис «очікуваного виводу»;
- почав би з CubeMX і `.ioc`, а не з ручного коду «у стилі CubeMX»;
- перевіряв би підтримку плати в симуляторі й таблицю AF для конкретного MCU, а не переносив досвід з F4.

## 5. Матеріали та посилання

1. STMicroelectronics. *DS13867: STM32C031x4/x6 datasheet.* https://www.st.com/resource/en/datasheet/stm32c031c6.pdf
2. STMicroelectronics. *RM0490: STM32C0x1 reference manual* (I2C timings, software reset). https://www.st.com/resource/en/reference_manual/rm0490-stm32c0x1-advanced-armbased-32bit-mcus-stmicroelectronics.pdf
3. STMicroelectronics. *UM2953: STM32 Nucleo-64 board (MB1717).* https://www.st.com/resource/en/user_manual/um2953-stm32-nucleo64-board-mb1717-stmicroelectronics.pdf
4. STMicroelectronics. *STM32CubeMX* 6.19.0. https://www.st.com/en/development-tools/stm32cubemx.html
5. STMicroelectronics. *stm32c0xx-hal-driver* v1.4.1 (`stm32c0xx_hal_i2c.c`: Mem_Read, Mem_Write, Master_Transmit, Master_Seq_Transmit_IT). https://github.com/STMicroelectronics/stm32c0xx-hal-driver
6. STMicroelectronics. *cmsis-device-c0*, *cmsis-core.* https://github.com/STMicroelectronics/cmsis-device-c0, https://github.com/STMicroelectronics/cmsis-core
7. InvenSense. *MPU-6000/6050 Product Specification, PS-MPU-6000A-00 rev 3.4.* https://invensense.tdk.com/wp-content/uploads/2015/02/MPU-6000-Datasheet1.pdf (16.12.2026 — 503, архівна копія: https://web.archive.org/web/2024/https://invensense.tdk.com/wp-content/uploads/2015/02/MPU-6000-Datasheet1.pdf)
8. InvenSense. *MPU-6000/6050 Register Map and Descriptions, RM-MPU-6000A-00 rev 4.2.* https://invensense.tdk.com/wp-content/uploads/2015/02/MPU-6000-Register-Map1.pdf
9. NXP. *PCF8574; PCF8574A — Remote 8-bit I/O expander for I²C-bus.* https://www.nxp.com/docs/en/data-sheet/PCF8574_PCF8574A.pdf
10. Wokwi Docs. *Supported Hardware.* https://docs.wokwi.com/getting-started/supported-hardware
11. Wokwi Docs. *STM32 Nucleo64 C031C6.* https://docs.wokwi.com/parts/board-st-nucleo-c031c6
12. Wokwi. *wokwi-boards: st-nucleo-c031c6/board.json.* https://github.com/wokwi/wokwi-boards/tree/main/boards/st-nucleo-c031c6
13. Wokwi Docs. *Automation scenarios* і *Wokwi CLI.* https://docs.wokwi.com/wokwi-ci/automation-scenarios
14. stm32duino. *PeripheralPins.c для STM32C031C(4-6)* (зведена таблиця AF). https://github.com/stm32duino/Arduino_Core_STM32/tree/main/variants/STM32C0xx
15. Hitachi. *HD44780U (LCD-II) datasheet*, Figure 24. https://www.sparkfun.com/datasheets/LCD/HD44780.pdf
16. Wokwi Docs. *wokwi-lcd1602.* https://docs.wokwi.com/parts/wokwi-lcd1602
17. NXP. *UM10204: I²C-bus specification and user manual* (Standard mode ≤ 100 kHz). https://www.nxp.com/docs/en/user-guide/UM10204.pdf
18. sigrok. *sigrok-cli, протокольний декодер i2c.* https://sigrok.org/wiki/Sigrok-cli

## 6. Відеозвіт

Відео (2:15): [Google Drive — відеозвіт ЛР1](https://drive.google.com/file/d/1FaKEK0b2zNrTxTeUJfwfi40CuQ0KPPkL/view?usp=sharing). Зміст:

- представлення (ім'я, курс, група);
- збірка в Docker;
- CubeMX: Pinout і Clock;
- запуск у Wokwi: звіт ініціалізації, потенціометр, нахил MPU-6050, кнопка HOLD/LIVE;
- запис логічного аналізатора «до/після».

Сценарій — [docs/lab_1/video-script.md](lab_1/video-script.md).

## 7. PRD

Див. [docs/PRD.md](PRD.md).
