# ЛР5: проєкт прошивки на QP/C поверх FreeRTOS

QP/C v8.1.6 (сабмодуль `firmware/Middlewares/qpc`, порт `ports/freertos`) поверх FreeRTOS V11.3.1 з ЛР4. Ядро — FreeRTOS. Вбудовані ядра QP (QV, QK, QXK) не використовуються: кожен активний об'єкт (AO) виконується у власній задачі FreeRTOS, яку створює `QActive_start()`. Інших прикладних задач немає, крім IDLE.

Стенд той самий, що в ЛР1–ЛР4: NUCLEO-C031C6 (Cortex-M0+, 48 МГц, 32 КБ флеш, 12 КБ RAM) у Wokwi, тік FreeRTOS 1000 Гц, UART 115200 Бод.

Ліцензія QP/C — подвійна: GPLv3 або комерційна (Quantum Leaps). Навчальна робота використовує GPLv3. Продукт із закритим кодом потребував би комерційної ліцензії (README, розділ «Ліцензії»).

Діаграми станів — [statecharts/](statecharts/): `*.puml` — джерела (PlantUML), `*.svg` — рендер. Імена станів і сигналів на діаграмах ті самі, що в коді.

## 1. Активні об'єкти і пріоритети

Правило призначення пріоритетів те саме, що в ЛР4: що жорсткіший дедлайн, то вищий пріоритет (rate/deadline-monotonic), довгі операції — внизу.

| AO | Пріоритет | Задачі ЛР4 | Власник ресурсу | Період / дедлайн | Вимоги PRD | Черга | Стек, слів | Чому такий пріоритет |
|---|---:|---|---|---|---|---:|---:|---|
| Controller | 6 | `btn` (6) | B1, LED_LIVE, LED_REC | реакція ≤ 100 мс | FR-06 | 8 | 128 | найкоротша робота і найжорсткіша реакція; кожен крок — мікросекунди |
| Sensor | 5 | `imu` (5) | I2C1, MPU-6050 | TICK 5 мс ± 0,5 мс | FR-01, FR-02, FR-10, FR-11 | 6 | 160 | найжорсткіший період; читання I²C — 1,7 мс у моделі |
| Servo | 4 | `servo` (4) | TIM3 (ШІМ pan, tilt) | TICK 20 мс | FR-03, FR-04, FR-05, FR-07, FR-08 | 12 | 128 | період 20 мс, у REC бере семпл, у PLAY виставляє наступний |
| Console | 3 | `cli` (3), `log` (2) | USART2 (консоль), USART1 (FT232RL) | відповідь ≤ 100 мс | FR-09, FR-10 (рядки) | 16 | 192 | людина чекає відповідь, мілісекунди не критичні |
| Traj | 2 | `traj` (2), `long` (1) | SPI1, W25Q64 | семпл — за 12 подій черги (0,24 с) | FR-07, FR-08, FR-09 | 12 | 160 | довгі операції флеш поступаються всім |

Задачу IDLE (пріоритет 0, стек 112 слів) створює FreeRTOS. Її хук простою відповідає за події консолі (розділ 6).

**Об'єднання задач ЛР4 (§3 методички дозволяє з обґрунтуванням).**

* `cli` + `log` → **Console**. У ЛР4 `log` існував лише для того, щоб `imu` не чекав UART. У ЛР5 UART має одного власника, а інші AO надсилають текст подією `TEXT` і не чекають. Окрема задача-логер стала б другим власником того самого передавача, що суперечить §4.1 п. 5.
* `traj` + `long` + м'ютекс `FLASH` → **Traj**. Обидві задачі ЛР4 працювали лише з W25Q64 і ділили її м'ютексом. У ЛР5 флеш має одного власника. Довга операція (dump, erase) іде RTC-кроками по сторінці чи сектору, тож окремий потік для неї не потрібен. Між кроками Traj обслуговує `STATUS` і семпли, а запити до флеш, що прийшли під час операції (REC_START, PLAY_START, ST), відкладає (`QActive_defer`), як `long_busy` у ЛР4.
* Capture (cap i2c|spi|pwm|uart) не має окремого AO. Кожен крок транзакції виконує власник своєї шини (Sensor, Traj, Servo, Console), у збірці `APP_CAP=1` (розділ 8).

Методичка радить ставити власника ресурсу вище за клієнтів (§5.8). Traj — виняток: він найнижчий, бо його робота — найдовша і найменш критична. Ціну цього виміряно сценарієм інверсії (§9.2, `os-inv`): якщо процесор займає AO середнього пріоритету, клієнт Traj чекає на 50 мс довше, ніж з власником вище за клієнта. У продукті клієнти Traj не чекають синхронно: `REC_SAMPLE` іде без відповіді. Відповіді чекає лише Controller у стані `starting`, але Controller не займає процесор, тож інверсії немає.

## 2. Заміна механізмів ЛР4

| ЛР4 | ЛР5 | Де |
|---|---|---|
| задача з нескінченним циклом | AO: машина станів у задачі, яку створює `QActive_start()` | п'ять AO, `main.c` |
| `vTaskDelayUntil` (imu 5 мс, servo 20 мс) | періодична часова подія `TICK` | Sensor, Servo |
| `vTaskDelay` в опитуванні BUSY флеш | часова подія `TIMEOUT` (POLL) щотіку і внутрішня подія `FLASH_READY` | Traj: `flash_start`, `Traj_traj` |
| м'ютекс `I2C` | AO-власник Sensor; самотест MPU — стан `busy`, відліки в ньому пропускаються з лічильником `i2c_busy` | Sensor |
| м'ютекс `FLASH` | AO-власник Traj; запити під час операції — `QActive_defer` | Traj |
| м'ютекс `CON` | AO-власник Console; текст — подія `TEXT` (динамічна, текстовий пул) | Console, `ao_printf` |
| сповіщення `btn` з EXTI | `BUTTON` (`StampEvt` з міткою часу) через `QACTIVE_POST_X_FROM_ISR`, запас 1 | `bsp_btn_from_isr` |
| сповіщення `cli` з USART2 RX, кільце 64 Б | кільце драйвера, рядок — `LINE` (`LineEvt`) з хука простою | `bsp.c: con_lines` |
| черга `q_traj` (`MSG_MODE`) | `REC_START`, `PLAY_START`, `TRAJ_STOP` від Controller; відповідь `TRAJ_READY`, `TRAJ_END` | Controller ↔ Traj |
| черга `q_traj` (`MSG_SAMPLE`) | `REC_SAMPLE` від Servo (`QACTIVE_POST_X`, запас 2: нема місця — семпл втрачено з лічильником) | Servo → Traj |
| черга `q_log` | `TEXT` від будь-якого AO до Console | `ao_printf` |
| сповіщення `cli` → `long` (op) | `CMD` dump, erase через Controller (лише в LIVE/HOLD) до Traj | Controller `idle` |
| змінна режиму і прапорці | стани Controller (`live`, `hold`, `starting`, `rec`, `play`) і Servo (`following`, `recording`, `holding`, `playing`) | діаграми |
| очікування з таймаутом | стан і часова подія: `restoring` (Sensor), `busy` (Sensor), `op` з `OP_TIMEOUT` (Traj) | діаграми |
| heap FreeRTOS (7680 Б) | немає: усі черги, стеки, пули статичні (`configSUPPORT_DYNAMIC_ALLOCATION 0`) | `main.c` |

У прикладному коді немає м'ютексів, семафорів, груп подій, сповіщень і прямих викликів черг FreeRTOS. Спільних змінних між AO немає. Виняток §4.1 п. 4 — вимірювальні лічильники `g_meas` (`App/meas.c`).

## 3. Події

| Сигнал | Тип події | Від → до | Статична / динамічна | Як надсилається |
|---|---|---|---|---|
| `BUTTON` | `StampEvt` (мітка першого спаду, такти) | EXTI13 → Controller | динамічна, малий пул | `Q_NEW_X_FROM_ISR` + `QACTIVE_POST_X_FROM_ISR`, запас 1; нема місця — `lost_lines`, кнопку знову дозволено |
| `LINE` | `LineEvt` (рядок ≤ 47 символів, мітка `'\n'`) | хук простою → Console | динамічна, текстовий пул | `Q_NEW_X` / `QACTIVE_POST_X`, запас 1; нема місця — `lost_lines` |
| `TX_DONE` | `QEvt` | хук простою → Console | статична | `QACTIVE_POST` |
| `AUX_DONE` | `QEvt` | USART1 → Console | статична | `QACTIVE_POST_FROM_ISR` |
| `TICK` | часова подія | тік → Sensor (5 мс), Servo (20 мс) | статична (`QTimeEvt`) | `QTIMEEVT_TICK_FROM_ISR` |
| `TIMEOUT` | часова подія | тік → Controller (брязкіт 20 мс), Sensor (старт MPU), Traj (POLL, повтор порції) | статична | те саме |
| `OP_TIMEOUT` | часова подія (внутрішня Traj) | тік → Traj | статична | те саме |
| `NEXT` | `QEvt` | Controller → собі | статична | `QACTIVE_POST_LIFO`: зміна режиму — першою після реакції на B1 |
| `FLASH_READY` | `QEvt` (внутрішня Traj) | Traj → собі | статична | `QACTIVE_POST_LIFO`: кінець операції флеш раніше за інші події |
| `SCAN` | `QEvt` | Console → Traj | статична | `QACTIVE_POST` |
| `READY` | `QEvt` | Traj → Controller; Controller → Console, Sensor | статична | `QACTIVE_POST` |
| `CMD` | `CmdEvt` (розібрана команда) | Console → власник; Controller → Traj | динамічна, малий пул | `QACTIVE_POST` (та сама подія пересилається без копіювання) |
| `ST` | `StEvt` (лічильники pass/fail) | ланцюжок Console → Sensor → Traj → Servo → Controller → Console | динамічна | `AO_CLONE` на кожному кроці |
| `STATUS` | `StatusEvt` (поля рядка STATUS) | ланцюжок Console → Controller → Sensor → Servo → Traj → Console | динамічна | `AO_CLONE` на кожному кроці |
| `MODE` | `ModeEvt` | Controller → Servo | динамічна | `QACTIVE_POST` |
| `REC_START`, `PLAY_START`, `TRAJ_STOP` | `QEvt` | Controller → Traj | статичні | `QACTIVE_POST` |
| `TRAJ_READY` | `ModeEvt` (режим, ok) | Traj → Controller | динамічна | `QACTIVE_POST` |
| `TRAJ_END` | `QEvt` | Traj → Controller | статична | `QACTIVE_POST` |
| `ORIENT` | `OrientEvt` (нахил, рух, lost) | Sensor → Servo, кожен відлік | динамічна | `QACTIVE_POST_X`; нема місця — `orient_lost` |
| `REC_SAMPLE` | `SampleEvt` | Servo → Traj, 50 Гц | динамічна | `QACTIVE_POST_X`, запас 2; нема місця — `rec_lost` |
| `PLAY_NEXT` | `StampEvt` (коли застосовано семпл) | Servo → Traj | динамічна | `QACTIVE_POST` |
| `PLAY_SAMPLE` | `SampleEvt` | Traj → Servo | динамічна | `QACTIVE_POST` |
| `TEXT` | `TextEvt` (≤ 160 символів, `ack`) | будь-який AO → Console | динамічна, текстовий пул | `Q_NEW_X` з запасом 1 (Traj — 2): нема місця — `lost_logs`, відправник не чекає |
| `TEXT_ACK` | `QEvt` | Console → Traj | статична | керування потоком dump: наступна порція — після передачі попередньої |
| `PING` | `QEvt` | Console (bsp) → Controller | статична | вимірювання перемикання контексту (`ctxsw`) |

Збірки сценаріїв додають `INV`, `INV_REQ`, `INV_DONE`, `HOG`, `SCN` (розділ 8). В основній збірці ці сигнали ніхто не надсилає.

Події ланцюжків (`ST`, `STATUS`) не копіюються в загальні структури: кожен власник клонує подію (`AO_CLONE`), дописує свої поля і надсилає далі. Читати подію після `QACTIVE_POST` не можна: її вже може обробляти й звільнити отримувач.

## 4. AO-власники ресурсів

| Ресурс | Власник (пріоритет) | Клієнти | Запит → відповідь | Обробка збоїв |
|---|---|---|---|---|
| I2C1 + MPU-6050 | Sensor (5) | Console (`cal`, `rate`, самотест через ланцюжок `ST`) | `CMD` → рядок `CAL,…`/`RATE,…`; `ST` → `ST,dev=MPU6050` у ланцюжку | `ok` → `failing` на першій помилці; понад 100 мс — `lost` (`ERR,IMU lost`), скидання шини (`i2c_recover`) кожні 100 мс; відповів — `restoring`: скидання MPU, `MPU6050_STARTUP_MS`, налаштування, `IMU,restored` |
| SPI1 + W25Q64 | Traj (2) | Controller (режими, dump, erase), Servo (семпли запису і відтворення), Console (`status`, самотест, `fault powerloss`) | `REC_START`/`PLAY_START` → `TRAJ_READY(ok)`; `REC_SAMPLE` — без відповіді; `PLAY_NEXT` → `PLAY_SAMPLE`; dump → `TEXT` порціями з `TEXT_ACK` | помилка програмування — `ERR,flash_program` і `TRAJ_END`; BUSY довше за `W25Q_T_SE_MAX` — кінець очікування; довга операція довша за `TRAJ_OP_TIMEOUT_MS` — `ERR,timeout,op=…`, `aborting` до кінця поточного стирання |
| USART2, USART1 | Console (3) | усі AO (`TEXT`, `STATUS`, `ST`) | `TEXT` → передача; `TEXT_ACK` — лише для Traj (dump) | текстовий пул вичерпано — відправник рахує `lost_logs` і не чекає; рядок довший за 47 — `ERR,unknown_command` |
| TIM3 | Servo (4) | Controller (`MODE`), Console (`servo`, `limits`) | `MODE` → стан; `CMD` → рядок `SERVO`/`LIMITS` | кут поза межами — обмежується `limits` |
| B1, LED | Controller (6) | — (переривання EXTI) | `BUTTON` → `NEXT` | брязкіт: наступне натискання дозволено після 2 опитувань відпущеної кнопки (20 мс) |

Кожен обмін власника — один RTC-крок без очікування: Sensor читає 14 байтів (1,7 мс у моделі), Traj починає стирання чи програмування і виходить з обробника, а BUSY опитує часова подія. Найдовше очікування клієнта — сума кроків власника, що стоять у черзі перед запитом. Його міряє сценарій інверсії (`os-inv`): від `INV_REQ` до `INV_DONE`.

## 5. Пам'ять (основна збірка, map-файл)

| Що | Розмір | Примітка |
|---|---:|---|
| Стеки AO | 3 072 Б | Traj 160, Console 192, Servo 128, Sensor 160, Controller 128 слів |
| Стек IDLE | 448 Б | 112 слів: хук простою надсилає події |
| Черги AO | 216 Б | 12 + 16 + 12 + 6 + 8 вказівників |
| Малий пул | 720 Б | 20 блоків по 36 Б: `CmdEvt`, `StatusEvt`, `StEvt`, `ModeEvt`, `OrientEvt`, `SampleEvt`, `StampEvt` |
| Текстовий пул | 1 232 Б | 7 блоків по 176 Б: `TextEvt`, `LineEvt` |
| Черги відкладених подій | 88 Б | Console 12, Controller 4, Traj 4, Sensor 2 |
| Об'єкти AO | 2 272 Б | з них Traj 896 (дві сторінки флеш по 256 Б) |
| Heap FreeRTOS | 0 | усе статичне |

Флеш основної збірки — 32 552 Б з 32 768 (text + data). Прошивка ЛР4 займала 32 556 Б, QP/C додає ≈ 4 КБ. Щоб вмістити його, код ущільнено без втрати функцій:

* LTO для ядра і QP (крім `port.c`/`portasm.c`), `-ffunction-sections` на лінкуванні;
* `configUSE_TRACE_FACILITY 0`: TASKS і STACK — по дескрипторах задач;
* цілочисельне ділення без знакових підпрограм libgcc;
* `Platform/libc_min.c`: `memcpy`, `memset`, `strlen`, `__udivmoddi4`, без C++-старту;
* таблиці GPIO і команд;
* `-fno-inline-small-functions`.

Перевірки контрактів QP (`Q_UNSAFE`) вимкнено в основній збірці і ввімкнено в хостових тестах та в збірках сценаріїв §9.3.4–9.3.5, де міряється `Q_onError` (журнал проблем звіту, №1).

## 6. Переривання

| Обробник | Пріоритет NVIC | Що робить | API |
|---|---:|---|---|
| TIM14 | 0 | лічильник часу платформи (`platform_micros`, `platform_cycles`) | — |
| EXTI4_15 (B1) | 1 | мітка часу першого спаду, `BUTTON` — лише на нове натискання | `Q_NEW_X_FROM_ISR`, `QACTIVE_POST_X_FROM_ISR`, `portYIELD_FROM_ISR` |
| USART2 | 2 | байт передачі в TDR; прийнятий байт у кільце 64 Б | — (лише драйвер) |
| USART1 | 2 | байт передачі FT232RL; кінець — `AUX_DONE` | `QACTIVE_POST_FROM_ISR`, `portYIELD_FROM_ISR` |
| SysTick, PendSV | 3 | тік FreeRTOS і хук тіку: `QTIMEEVT_TICK_FROM_ISR`, вікно завантаження CPU | `QTIMEEVT_TICK_FROM_ISR`, `portYIELD_FROM_ISR` |

У Cortex-M0+ немає BASEPRI: критична секція порту ARM_CM0 — `cpsid i`, і `FromISR`-виклики допустимі з будь-якого пріоритету (як у ЛР4). Модель Wokwi ігнорує PRIMASK, тож збірка для Wokwi емулює маску (`Core/Src/stm32c0xx_it.c`, з ЛР4).

**Чому USART2 не викликає QP.** У моделі Wokwi `Q_NEW_X_FROM_ISR` і `QACTIVE_POST_X_FROM_ISR` тривають по 76 мкс (виміряно щупом на виводі MARK). Модель I²C не розтягує SCL. Переривання довше за ≈ 100 мкс в адресній фазі обміну з MPU-6050 лишало драйвер чекати прапорця до таймауту 5 мс: читання тривало 7,4 мс замість 1,7. Тому обробник USART2 лише переносить байти. Рядок у `LineEvt` збирає хук простою (`con_lines` у `bsp.c`) задачними `Q_NEW_X`/`QACTIVE_POST_X`, він же надсилає `TX_DONE`. Результат у `sc1-dump`: 0 довгих читань і `imu_err` 0 проти 4 і 2. Ціна: команда доходить до Console, лише коли процесор вільний. Під перевантаженням (збірка `slow-ctrl`, простій 1 %) відповіді повільні. Докладно — журнал проблем звіту (№8, №9).

## 7. Конфігурація QP (`firmware/App/qp_config.h`) і FreeRTOS

| Параметр | Значення | Чому |
|---|---|---|
| `QF_MAX_ACTIVE` | 6 | п'ять AO, пріоритети 2–6 |
| `QF_MAX_EPOOL` | 2 | малий і текстовий пули |
| `QF_MPOOL_CTR_SIZE` | 1 | блоків у пулі < 256 |
| `QF_MAX_TICK_RATE` | 1 | одна частота часових подій — тік FreeRTOS |
| `Q_UNSAFE` | основна збірка | без перевірок контрактів; `APP_QP_CHECKS=1` вмикає їх |
| `configTICK_RATE_HZ` | 1000 | як у ЛР4; варіант 200 Гц — збірка `tick200` |
| `configMAX_PRIORITIES` | 7 | IDLE + пріоритети AO 2–6 |
| `configSUPPORT_DYNAMIC_ALLOCATION` | 0 | heap не потрібен |
| `configUSE_IDLE_HOOK` | 1 | події консолі (`LINE`, `TX_DONE`) |
| `configUSE_TICK_HOOK` | 1 | часові події QP і вікно завантаження CPU |
| `configCHECK_FOR_STACK_OVERFLOW` | 2 | хук переповнення стека, як у ЛР4 |

Заповненість черг AO в порті FreeRTOS `QActive_getQueueMin()` не дає: черга — це черга FreeRTOS, а не `QEQueue`. Тому найбільше заповнення черги міряє хук `traceQUEUE_RECEIVE` у `bsp.c` у момент, коли задача AO забирає подію. Мінімум вільних місць у пулах дає `QF_getPoolMin()`, у чергах відкладених подій — поле `nMin`. Усе це друкує команда `qstat`.

## 8. Збірки

| Збірка | Як зібрати | Що відрізняється |
|---|---|---|
| основна | `make` | вимірювання (`stats`, `tasks`, `qstat`…), без cap, `Q_UNSAFE` |
| cap | `RTOS_DEFS=-DAPP_CAP=1` | транзакції ЛР2 для аналізатора; звіти вимірювань — `ERR,meas_not_in_this_build` |
| сценарії §9.2–9.3 | `RTOS_DEFS=-DAPP_SCN=N` (`App/scenario.h`, `VARIANTS_LR5` у `tools/run_scenarios.py`) | кожна ламає одне правило або звужує один ресурс; без `perfcal`, `hist`, `evt`, `stack`, `ctxsw` і повної довідки (`APP_LEAN`) |

| N | Збірка | Що змінено | Сценарій |
|---:|---|---|---|
| 1 | `faults` | `fault invmutex`/`invsem` — інверсія з AO-власником (вище за клієнта / на своєму пріоритеті), `fault starve`, `fault qflood` (`POST_X` з запасом) | §9.2, §9.3.4 |
| 2 | `mutex` | Sensor і Traj ділять «шину» під м'ютексом FreeRTOS, Traj тримає його до кінця запису у флеш; `fault invmutex`/`invsem` — м'ютекс і семафор, як у ЛР4 | §9.3.1 |
| 3 | `block-flash` | Traj чекає BUSY у обробнику: `while (busy) vTaskDelay(1)` | §9.3.2 |
| 4 | `block-sensor` | власник I²C чекає в обробнику 5 мс | §9.3.2 |
| 5 | `op-timeout` | таймаут довгої операції 200 мс | §9.3.6, база §9.3.3 |
| 6 | `long-step` | erase одним RTC-кроком, таймаут 200 мс | §9.3.3 |
| 7 | `slow-ctrl` | Controller кожні 100 мс виконує 30 мс роботи без блокування | §9.3.3 |
| 8 | `qflood-nomarg` | `fault qflood` через `QACTIVE_POST_FROM_ISR` без запасу; перевірки QP | §9.3.4 |
| 9 | `pool1` | малий пул — 1 блок; перевірки QP | §9.3.5 |
| 10 | `stack-small` | стек Sensor 112 слів (виміряно 127) | §9.2 |
| — | `tick200` | `RTOS_TICK_HZ=200` | §9.2 |

Блокувальні виклики FreeRTOS, які збірки сценаріїв роблять з обробників (`vTaskDelay`, м'ютекс, `vTaskPrioritySet`), живуть у `bsp.c` (`bsp_scn_*`). Тому перевірка §4.4 основної збірки лишається порожньою, а порушення правил видно в коді явно, під `#if APP_SCN`.

## 9. Перевірка дотримання принципів (§4.4)

```
grep -rnE 'xSemaphore|xQueue|vTaskDelay|TaskNotify|EventGroup|xTimer' firmware/App --include='*.c' --exclude=bsp.c --exclude=main.c
grep -rn 'HAL_Delay' firmware/App
```

Обидві команди дають порожній результат. `tools/check_deps.py` додатково перевіряє, що файли AO не включають заголовків FreeRTOS і HAL, а `bsp.c` — єдиний файл `App/`, якому дозволено FreeRTOS. Винятки, описані вище:

* вимірювальні лічильники `g_meas` (§4.1 п. 4);
* хук простою з подіями консолі (розділ 6) — це BSP, не AO.
