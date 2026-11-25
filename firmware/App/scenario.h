/**
 * @file    scenario.h
 * @brief   Збірки сценаріїв ЛР5 §9.2–9.3: make RTOS_DEFS="-DAPP_SCN=N" (tools/run_scenarios.py, VARIANTS_LR5).
 *          Кожен варіант навмисно ламає одне правило моделі AO (§4.1) або звужує один ресурс, щоб виміряти наслідок.
 *          Основна збірка — APP_SCN=0: жодного коду звідси в ній немає. Блокувальні виклики FreeRTOS, які сценарії
 *          роблять з обробників (vTaskDelay, м'ютекс), живуть у bsp.c під тими самими умовами; перевірка §4.4 для
 *          основної збірки від цього не змінюється. Результати — docs/lab5-report.md.
 */
#ifndef SCENARIO_H
#define SCENARIO_H

#include <stdbool.h>
#include <stdint.h>

#ifndef APP_SCN
#define APP_SCN 0
#endif

#define SCN_FAULTS        1  /* §9.2: fault invmutex|invsem (інверсія з AO-власником), starve, qflood (POST_X з запасом) */
#define SCN_MUTEX         2  /* §9.3.1: Sensor і Traj ділять «шину» під м'ютексом; fault invmutex|invsem — як у ЛР4 */
#define SCN_BLOCK_FLASH   3  /* §9.3.2: Traj чекає BUSY флеш у обробнику: while (busy) vTaskDelay(1) */
#define SCN_BLOCK_SENSOR  4  /* §9.3.2: власник I2C (Sensor) чекає 5 мс в обробнику TICK */
#define SCN_OP_TIMEOUT    5  /* §9.3.6 і база §9.3.3: таймаут довгої операції 200 мс, коротший за dump і erase */
#define SCN_LONG_STEP     6  /* §9.3.3: erase одним RTC-кроком (16 секторів, BUSY — активним опитуванням), таймаут 200 мс */
#define SCN_SLOW_CTRL     7  /* §9.3.3: Controller кожні 100 мс виконує 30 мс роботи, не блокуючись */
#define SCN_QFLOOD_NOMARG 8  /* §9.3.4: fault qflood через QACTIVE_POST_FROM_ISR без запасу -> Q_onError (qf_port) */
#define SCN_POOL1         9  /* §9.3.5: пул малих подій — 1 блок -> Q_onError (qf_dyn) */
#define SCN_STACK_SMALL   10 /* §9.2: стек Sensor 112 слів, нижче виміряних 127 -> хук переповнення */

/* Події консолі (LINE, TX_DONE): 0 — з хука простою (основна збірка), 1 — з переривання USART2, як було б на
 * кристалі; у моделі Wokwi post з ISR довгий для адресної фази I2C (журнал проблем ЛР5) */
#ifndef APP_CON_ISR
#define APP_CON_ISR 0
#endif

/* Збірки сценаріїв мають вмістити у 32 КБ свій код: без звітів, які в цих сценаріях не потрібні (perfcal, hist, evt,
 * повна довідка). Відповідь на них — ERR,meas_not_in_this_build */
#define APP_LEAN (APP_SCN != 0)
#define SCN_STR_(x) #x
#define SCN_STR(x)  SCN_STR_(x)

/* Сценарії ресурсів §9.2–9.3.1 */
#define SCN_INV_HOLD_MS   50u  /* власник ресурсу зайнятий, як long у ЛР4 */
#define SCN_INV_MEDIUM_MS 100u /* середній пріоритет займає процесор, як log у ЛР4 */
#define SCN_STARVE_MS     3000u
#define SCN_QFLOOD_N      50u

#if APP_SCN == SCN_OP_TIMEOUT || APP_SCN == SCN_LONG_STEP
#define TRAJ_OP_TIMEOUT_MS 200u
#endif

/* bsp.c, лише в збірках сценаріїв (FreeRTOS бачить тільки BSP, §4.1 п. 9) */
enum { SCN_RES_MUTEX = 0, SCN_RES_SEM, SCN_RES_BUS };
void bsp_scn_delay(uint32_t ms);                  /* vTaskDelay: блокування в обробнику (§9.3.2, порушення п. 2) */
bool bsp_scn_take(unsigned res, uint32_t ms);     /* м'ютекс або двійковий семафор (§9.3.1, порушення п. 5) */
void bsp_scn_give(unsigned res);
void bsp_scn_prio(void *ao, unsigned prio);       /* пріоритет задачі AO на час сценарію інверсії */
void bsp_scn_busy(uint32_t us);                   /* робота без блокування: активне очікування часу */

#endif /* SCENARIO_H */
