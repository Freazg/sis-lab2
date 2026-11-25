/**
 * @file    meas.h
 * @brief   Вимірювальні лічильники ЛР3–ЛР5: STAT, JITTER, LOAD, CNT, HIST, EVT у форматі ЛР3 §5.1.
 *          Єдиний дозволений виняток із правила «немає спільних змінних» (методичка ЛР5 §4.1 п. 4):
 *          кожен лічильник пише один AO, читає і скидає Console. Багатослівні записи — у критичній
 *          секції QP, тож зріз, який друкує Console, узгоджений.
 */
#ifndef MEAS_H
#define MEAS_H

#include <stdint.h>

#include "perf.h"
#include "qpc.h"

typedef enum {
  APP_ST_CLI = 0, APP_ST_BTN, APP_ST_IMU, APP_ST_SERVO, APP_ST_REC, APP_ST_PLAY, APP_ST_LOOP,
  APP_ST_I2C, APP_ST_PROG, APP_ST_ERASE, APP_ST_READ,
  APP_ST_BTN_LAT, APP_ST_CMD_LAT, APP_ST_E2E,
  APP_ST_COUNT
} app_stat_t;

typedef enum {
  APP_EV_BOOT = 0, APP_EV_BTN_PRESS, APP_EV_MODE, APP_EV_ERASE_START, APP_EV_ERASE_DONE,
  APP_EV_PROG_START, APP_EV_PROG_DONE, APP_EV_DUMP_START, APP_EV_DUMP_DONE, APP_EV_IMU_LOST,
  APP_EV_IMU_RESTORED, APP_EV_COUNT
} app_event_t;

#define APP_EVT_LOG 32u /* степінь двійки */

typedef struct {
  uint32_t t_us;
  uint32_t id;
} app_evt_t;

typedef enum { MEAS_JIT_IMU = 0, MEAS_JIT_SERVO, MEAS_JIT_COUNT } meas_jit_t;

typedef struct {
  uint32_t cyc_per_us;
  perf_stat_t st[APP_ST_COUNT];
  perf_jitter_t jit[MEAS_JIT_COUNT];
  uint32_t jit_prev[MEAS_JIT_COUNT];
  uint8_t jit_prev_valid[MEAS_JIT_COUNT];
  uint8_t load_last, load_min, load_max;
  app_evt_t evt[APP_EVT_LOG];
  uint32_t evt_n;
  /* CNT і OSCNT */
  uint32_t imu_err;
  uint32_t btn_events;
  uint32_t lost_lines;  /**< рядок команди не вмістився в пул або чергу Console (ISR) */
  uint32_t lost_logs;   /**< TextEvt не виділено: пул текстів вичерпано */
  uint32_t lost_defer;  /**< черга відкладених подій Console заповнена */
  uint32_t rec_lost;    /**< семпл REC не прийнято (черга Traj без запасу) */
  uint32_t orient_lost; /**< відлік IMU не прийнято Servo */
  uint32_t i2c_busy;    /**< відлік IMU пропущено: шиною користується самотест або cap (як OSCNT ЛР4) */
  uint32_t ping_t1;     /**< такти: Controller отримав PING (ctxsw) */
  struct {
    const char *name;
    const QEQueue *q;     /**< черга відкладених подій AO: QSTAT читає nMin */
  } defer[4];
  uint8_t ndefer;
} meas_t;

extern meas_t g_meas;

void meas_init(uint32_t cyc_per_us, uint32_t imu_period_us);
void meas_add(app_stat_t id, uint32_t cycles);
/** Джитер періодичної роботи; now — такти на початку обробки TICK (аналог місця після vTaskDelayUntil). */
void meas_jitter(meas_jit_t j, uint32_t now);
void meas_evt(app_event_t id, uint32_t t_us);
void meas_load(uint8_t pct);
void meas_reset(uint32_t imu_period_us);
/** Копія для друку без розриву: Console друкує зріз, поки інші AO пишуть далі. */
void meas_snapshot_stat(app_stat_t id, perf_stat_t *out);
void meas_inc(uint32_t *ctr);
/** Черга відкладених подій AO для рядка DEFER у QSTAT (з конструктора AO). */
void meas_defer_register(const char *name, const QEQueue *q);

#endif /* MEAS_H */
