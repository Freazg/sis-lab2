/**
 * @file    FreeRTOSConfig.h
 * @brief   Конфігурація ядра FreeRTOS V11.3.1 (порт GCC/ARM_CM0) для STM32C031C6.
 *          ЛР5: ядро під QP/C (порт ports/freertos). Відносно ЛР4 змінено лише те, чого вимагає QP
 *          (методичка ЛР5 §7.5): статичне виділення, trace-макрос черг для QSTAT (§8.4). Heap прибрано: AO, черги і стеки статичні (§4.1 п. 8).
 *          Кожне значення, змінене відносно типового (FreeRTOS/Demo, «Customisation»),
 *          пояснено поруч; зведення — docs/rtos-design.md.
 *
 * Варіанти збірки для сценаріїв методички ЛР4 §7.2 задаються з командного рядка make:
 *   RTOS_TICK_HZ      — частота тіку (§7.2.6), типово 1000
 *   RTOS_STACK_CHECK  — configCHECK_FOR_STACK_OVERFLOW (§7.2.2), типово 2
 *   Сценарії ЛР5 §9.2–9.3 задає App/scenario.h (APP_SCN=…), а не цей файл
 */
#ifndef FREERTOS_CONFIG_H
#define FREERTOS_CONFIG_H

#include <stdint.h>

/* Лічильник часу для run-time stats і trace: мкс від скидання (TIM14, Platform/platform.c).
 * DWT CYCCNT на Cortex-M0+ немає (ARMv6-M), тому джерело — апаратний таймер. */
extern uint32_t platform_micros(void);
extern void bsp_trace_switched_in(unsigned prio);
extern void bsp_trace_queue_rx(const void *q, unsigned waiting);

/* ---- Планувальник -------------------------------------------------------- */
#define configUSE_PREEMPTION                    1
#define configUSE_TIME_SLICING                  1
#define configUSE_PORT_OPTIMISED_TASK_SELECTION 0   /* на Cortex-M0+ немає CLZ */
#define configUSE_TICKLESS_IDLE                 0
#define configCPU_CLOCK_HZ                      48000000UL
#ifndef RTOS_TICK_HZ
#define RTOS_TICK_HZ                            1000
#endif
#define configTICK_RATE_HZ                      RTOS_TICK_HZ
#define configMAX_PRIORITIES                    7   /* 0 idle, 1…6 — AO (QF_MAX_ACTIVE = 6, App/qp_config.h), як у ЛР4 */
#define configMINIMAL_STACK_SIZE                112 /* слів; стек idle: у ЛР5 хук простою передає байти консолі і кличе QACTIVE_POST */
#define configMAX_TASK_NAME_LEN                 8
#define configTICK_TYPE_WIDTH_IN_BITS           TICK_TYPE_WIDTH_32_BITS
#define configIDLE_SHOULD_YIELD                 1
#define configENABLE_MPU                        0

/* ---- Механізми взаємодії ------------------------------------------------- */
#define configUSE_TASK_NOTIFICATIONS            1
#define configTASK_NOTIFICATION_ARRAY_ENTRIES   1
#define configUSE_MUTEXES                       1
#define configUSE_RECURSIVE_MUTEXES             0
#define configUSE_COUNTING_SEMAPHORES           0
#define configQUEUE_REGISTRY_SIZE               0
#define configUSE_QUEUE_SETS                    0
#define configUSE_STREAM_BUFFERS                0   /* прийом UART: кільцевий буфер ISR + сповіщення задачі */
#define configUSE_EVENT_GROUPS                  0
#define configUSE_TIMERS                        0   /* програмні таймери не потрібні: усі періоди — задачі */
#define configUSE_CO_ROUTINES                   0

/* ---- Пам'ять -------------------------------------------------------------- */
#define configSUPPORT_STATIC_ALLOCATION         1   /* порт QP створює задачі й черги AO статично */
#define configSUPPORT_DYNAMIC_ALLOCATION        0   /* heap не потрібен: усе статичне (§4.1 п. 8) */
#define configKERNEL_PROVIDED_STATIC_MEMORY     0   /* пам'ять idle — App/bsp.c */

/* ---- Хуки і діагностика (§4.11) ------------------------------------------ */
#ifndef RTOS_STACK_CHECK
#define RTOS_STACK_CHECK                        2
#endif
#define configCHECK_FOR_STACK_OVERFLOW          RTOS_STACK_CHECK
#define configUSE_MALLOC_FAILED_HOOK            0   /* malloc ядро не викликає */
#define configUSE_IDLE_HOOK                     1   /* ЛР5: передача консолі (App/bsp.c) */
#define configUSE_TICK_HOOK                     1   /* часові події QP (QTIMEEVT_TICK_FROM_ISR) і вікно завантаження CPU */
#define configGENERATE_RUN_TIME_STATS           1
#define configUSE_TRACE_FACILITY                0   /* TASKS і STACK — по дескрипторах задач (App/bsp.c), флеш */
#define configUSE_STATS_FORMATTING_FUNCTIONS    0   /* потребує heap; рядки TASKS у тому самому форматі друкує App/bsp.c */
#define configRUN_TIME_COUNTER_TYPE             uint32_t /* мкс: переповнення через 71 хв */
#define portCONFIGURE_TIMER_FOR_RUN_TIME_STATS()    /* TIM14 запущено в HAL_Init() */
#define portGET_RUN_TIME_COUNTER_VALUE()        platform_micros()
/* Порушене припущення ядра -> інструкція udf -> HardFault, який друкує адресу перевірки (App/bsp.c). У ЛР4 тут був
 * виклик з номером рядка; адреса так само вказує місце (addr2line), а кожна перевірка на ~6 Б коротша (флеш під QP) */
#define configASSERT(x)                         do { if ((x) == 0) { __builtin_trap(); } } while (0)

/* Хронологія задач (ЛР5 §8.2): пріоритет задачі на службові піни; час idle для завантаження CPU */
#if BOARD_WOKWI
/* Симулятор: вибір наступної задачі в PendSV — під емульованою маскою (Rtos/wokwi/portmacro.h) */
extern void wokwi_disable_irq(void);
extern void wokwi_enable_irq(void);
#define traceTASK_SWITCHED_OUT()                wokwi_disable_irq()
#define traceTASK_SWITCHED_IN()                 do { bsp_trace_switched_in((unsigned)pxCurrentTCB->uxPriority); \
                                                     wokwi_enable_irq(); } while (0)
#define configCHECK_HANDLER_INSTALLATION        0   /* PendSV_Handler — обгортка в Core/Src/stm32c0xx_it.c */
#else
#define traceTASK_SWITCHED_IN()                 bsp_trace_switched_in((unsigned)pxCurrentTCB->uxPriority)
#endif

/* Найбільша заповненість черги кожного AO (ЛР5 §8.4): у момент, коли задача забирає подію */
#define traceQUEUE_RECEIVE(pxQueue)             bsp_trace_queue_rx((pxQueue), (unsigned)(pxQueue)->uxMessagesWaiting)

/* ---- Переривання ----------------------------------------------------------- */
/* Порт ARM_CM0: у Cortex-M0+ немає BASEPRI, критична секція — cpsid i, тобто маскуються всі
 * переривання. configMAX_SYSCALL_INTERRUPT_PRIORITY у цьому порту не використовується; API ядра
 * з суфіксом FromISR можна кликати з будь-якого ISR. SysTick і PendSV — найнижчий пріоритет (3). */
#define configKERNEL_INTERRUPT_PRIORITY         3

/* ---- Набір API ------------------------------------------------------------ */
#define INCLUDE_vTaskDelay                      1   /* лише сценарій §9.3.2 (блокування в обробнику) */
#define INCLUDE_xTaskDelayUntil                 0   /* періоди — часові події QP */
#define INCLUDE_vTaskSuspend                    1   /* portMAX_DELAY = чекати без timeout */
#define INCLUDE_uxTaskGetStackHighWaterMark     1
#define INCLUDE_xTaskGetSchedulerState          1
#define INCLUDE_xTaskGetIdleTaskHandle          1
#if defined(APP_SCN) && APP_SCN == 1
#define INCLUDE_vTaskPrioritySet                1   /* сценарій інверсії з AO-власником (App/scenario.h) */
#else
#define INCLUDE_vTaskPrioritySet                0
#endif
#define INCLUDE_uxTaskPriorityGet               0
#define INCLUDE_vTaskDelete                     0   /* задачі створюються лише на старті */
#define INCLUDE_xTaskGetCurrentTaskHandle       0

#endif /* FREERTOS_CONFIG_H */
