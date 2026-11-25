/**
 * @file    ao.h
 * @brief   ЛР5: активні об'єкти QP/C поверх FreeRTOS. Сигнали, події, пріоритети, конструктори.
 *          Файли AO (controller.c, sensor.c, servo.c, console.c, traj.c, capture.c) використовують
 *          лише API QP і app_hw_t; FreeRTOS бачать тільки bsp.c і main.c (методичка §4.1 п. 9).
 *          Схема AO, ресурси і протоколи — docs/qp-design.md, діаграми — docs/statecharts/.
 */
#ifndef AO_H
#define AO_H

#include <stdbool.h>
#include <stdint.h>

#include "app_hw.h"
#include "cli.h"
#include "qpc.h"
#include "scenario.h"

/* Транзакції ЛР2 для логічного аналізатора (cap i2c|spi|pwm|uart|anomaly) — окрема збірка APP_CAP=1. В основній
 * cap відповідає ERR,cap_not_in_this_build, як у збірці зі сценаріями ЛР4: усе разом із QP не вміщається у
 * 32 КБ флеш (розрахунок по байтах — docs/qp-design.md). У вимірюваннях ЛР3–ЛР5 cap участі не бере */
#ifndef APP_CAP
#define APP_CAP 0
#endif
/* Звіти вимірювань (stats, hist, evt, perfcal, tasks, stack, heap, ctxsw, qstat). У збірці cap їх немає: на запис шин
 * аналізатором вони не потрібні, а разом з cap прошивка не вміщається у 32 КБ. Відповідь — ERR,meas_not_in_this_build */
#ifndef APP_MEAS
#define APP_MEAS (!APP_CAP)
#endif

/* ---- Пріоритети: порядок задач ЛР4 (rate/deadline-monotonic), обґрунтування — qp-design.md ---- */
enum {
  PRIO_TRAJ = 2,       /* traj (2) + long (1) + м'ютекс FLASH: власник SPI1/W25Q64, dump і erase */
  PRIO_CONSOLE = 3,    /* cli (3) + log (2): власник USART2/USART1; відправники TEXT не чекають */
  PRIO_SERVO = 4,      /* servo (4): період 20 мс, власник TIM3 */
  PRIO_SENSOR = 5,     /* imu (5): період 5 мс ± 0,5 мс, власник I2C1 */
  PRIO_CONTROLLER = 6, /* btn (6): реакція на B1, режими, власник B1 і LED */
};

/* ---- Сигнали --------------------------------------------------------------------------- */
enum AppSignals {
  /* з переривань (bsp.c) */
  BUTTON_SIG = Q_USER_SIG, /* StampEvt: EXTI13, мітка першого спаду */
  LINE_SIG,                /* LineEvt: USART2 RX, рядок команди */
  TX_DONE_SIG,             /* USART2: буфер Console передано */
  AUX_DONE_SIG,            /* USART1: буфер Console передано */
  /* часові події */
  TICK_SIG,    /* періодична: Sensor 5 мс, Servo 20 мс */
  TIMEOUT_SIG, /* одноразова: брязкіт, опитування BUSY, таймаут операції, паузи cap */
  NEXT_SIG,    /* Controller собі: наступний режим після реакції на B1 (LIVE->HOLD->REC->PLAY->LIVE) */
  /* старт (Console після банера і самотесту) */
  SCAN_SIG,  /* Console -> Traj: сканування траєкторії; відповідь TEXT і READY_SIG */
  READY_SIG, /* Traj -> Controller: старт режиму LIVE; Controller -> Sensor: старт вимірів */
  /* команди Console -> власник */
  CMD_SIG, /* CmdEvt: розібрана команда для AO-власника ресурсу */
  /* ланцюжки збирання відповіді */
  ST_SIG,     /* StEvt: самотест, кожен власник перевіряє свої пристрої і передає далі */
  STATUS_SIG, /* StatusEvt: рядок STATUS, кожен власник додає свої поля */
  /* режими */
  MODE_SIG,      /* ModeEvt: Controller -> Servo, новий режим */
  REC_START_SIG, /* Controller -> Traj */
  PLAY_START_SIG,
  TRAJ_STOP_SIG,   /* Controller -> Traj: кінець REC або PLAY */
  TRAJ_READY_SIG,  /* ModeEvt: Traj -> Controller, результат REC_START / PLAY_START */
  TRAJ_END_SIG,    /* Traj -> Controller: траєкторія закінчилась або флеш заповнена */
  /* дані */
  ORIENT_SIG,      /* OrientEvt: Sensor -> Servo, кожен відлік IMU */
  REC_SAMPLE_SIG,  /* SampleEvt: Servo -> Traj у REC */
  PLAY_NEXT_SIG,   /* StampEvt: Servo -> Traj у PLAY: семпл застосовано, потрібен наступний */
  PLAY_SAMPLE_SIG, /* SampleEvt: Traj -> Servo */
  /* текст для UART: пише лише Console */
  TEXT_SIG,     /* TextEvt */
  TEXT_ACK_SIG, /* Console -> Traj: порцію dump передано (керування потоком) */
  PING_SIG,     /* Console -> Controller: вимірювання перемикання контексту (ctxsw) */
  /* лише збірки сценаріїв §9.2–9.3 (scenario.h) */
  INV_SIG,      /* інверсія: Console -> Traj (зайняти ресурс), Traj -> Console (зайнято), Console -> Sensor (запит) */
  INV_REQ_SIG,  /* інверсія: Sensor -> Traj, запит до власника ресурсу */
  INV_DONE_SIG, /* інверсія: Traj -> Sensor, відповідь */
  HOG_SIG,      /* Console собі: 1 мс роботи середнього пріоритету */
  SCN_SIG,      /* Controller собі: голодування; періодична робота SCN_SLOW_CTRL */
  MAX_SIG
};

/* ---- Події ----------------------------------------------------------------------------- */
#define TEXT_MAX 160u /* найдовший рядок ЛР4 (ST,dev=MPU6050) — 150 символів */

typedef struct { /* BUTTON: t — такти TIM14 у момент першого спаду (ISR); PLAY_NEXT: мкс, коли застосовано семпл */
  QEvt super;
  uint32_t t;
} StampEvt;

typedef struct {
  QEvt super;
  uint32_t t_eol; /* такти в момент '\n' у ISR */
  uint8_t stamped;
  uint8_t overflow;
  char s[CLI_LINE_MAX];
} LineEvt;

typedef struct {
  QEvt super;
  cli_cmd_t cmd;
} CmdEvt;

typedef struct {
  QEvt super;
  uint8_t mode; /* app_mode_t */
  uint8_t ok;
} ModeEvt;

typedef struct {
  QEvt super;
  int32_t roll_cdeg, pitch_cdeg;
  uint32_t t_motion; /* такти моменту виявлення руху (FR-03), дійсні, якщо motion */
  uint8_t motion;
  uint8_t lost; /* FR-10: серво лишаються в останньому положенні */
} OrientEvt;

typedef struct {
  QEvt super;
  int16_t pan, tilt; /* 0,1° */
} SampleEvt;

typedef struct {
  QEvt super;
  QActive *ack; /* не NULL — Console надішле TEXT_ACK після передачі */
  uint8_t len;
  char s[TEXT_MAX];
} TextEvt;

typedef struct {
  QEvt super;
  uint8_t pass, fail;
  uint8_t boot; /* самотест при старті: після SUMMARY — сканування траєкторії */
} StEvt;

typedef struct {
  QEvt super;
  uint32_t t_eol;
  uint8_t stamped;
  uint8_t mode;
  uint8_t imu_lost;
  int32_t pitch_cdeg, roll_cdeg, pan_cdeg, tilt_cdeg;
  uint32_t rec;
} StatusEvt;

/* ---- Активні об'єкти -------------------------------------------------------------------- */
extern QActive *const AO_Controller;
extern QActive *const AO_Sensor;
extern QActive *const AO_Servo;
extern QActive *const AO_Traj;
extern QActive *const AO_Console;

void Controller_ctor(const app_hw_t *hw);
void Sensor_ctor(const app_hw_t *hw);
void Servo_ctor(const app_hw_t *hw);
void Traj_ctor(const app_hw_t *hw);
void Console_ctor(const app_hw_t *hw);

/* ---- Спільне для AO (ao_util.c) -------------------------------------------------------- */
#define APP_IMU_PERIOD_US   5000u  /* FR-01: 200 Гц */
#define APP_IMU_TOL_US      500u   /* FR-01: ±0.5 мс */
#define APP_SERVO_PERIOD_US 20000u /* FR-04: 50 Гц */
#define APP_IMU_LOST_MS     100u   /* FR-10 */
#define APP_BTN_RELEASE_MS  20u    /* B1 відпущена стабільно: кінець брязкоту */
#define APP_CAL_SAMPLES     200u   /* 1 с при 200 Гц */
#define APP_TRAJ_BASE       0x000000u
#define APP_TRAJ_SECTORS    16u    /* 64 КБ: 256 сторінок, 10 хв запису при 50 Гц */

typedef enum { APP_MODE_LIVE = 0, APP_MODE_HOLD, APP_MODE_REC, APP_MODE_PLAY } app_mode_t;

/** Тіків FreeRTOS на n мс, не менше одного (BSP_TICKS_PER_SEC = configTICK_RATE_HZ). */
uint32_t ao_ms(uint32_t ms);
/** Період у мкс -> тіки, округлення до найближчого, не менше одного. */
uint32_t ao_us_ticks(uint32_t us);
extern uint32_t g_tick_us; /**< період тіку, мкс (задає main.c до старту AO) */

/** printf у текстову подію для Console. Якщо пул вичерпано, рядок втрачено (лічильник QSTAT).
 *  sender — AO-відправник для читача коду; без трасування QS він не передається (флеш, docs/qp-design.md). */
#define ao_print(sender_, ...) ((void)(sender_), ao_printf(__VA_ARGS__))
void ao_printf(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
/** Надіслати власнику нову CmdEvt з розібраною командою. */
void ao_post_cmd(QActive *to, const cli_cmd_t *cmd, QActive *sender);
/** Нова динамічна подія з тим самим сигналом і полями: ланцюжки ST і STATUS доповнюють копію,
 *  бо отриману подію змінювати не можна (на неї можуть посилатися інші). */
QEvt *ao_clone(QEvt const *e, uint_fast16_t size);
#define AO_CLONE(T_, e_) ((T_ *)ao_clone((e_), (uint_fast16_t)sizeof(T_)))
const char *ao_mode_name(uint8_t m);

#endif /* AO_H */
