/**
 * @file    sensor.c
 * @brief   AO Sensor (пріоритет 5, задача imu ЛР4): відлік MPU-6050 з періодом 5 мс (FR-01), оцінка нахилу,
 *          виявлення руху (FR-03), втрата і відновлення сенсора (FR-10). Власник I2C1: самотест MPU і
 *          транзакції cap i2c|anomaly виконує теж Sensor, між своїми відліками (стан busy).
 *            sensor ⊃ { on ⊃ { ok ⊃ { tracking, calibrating }, bad ⊃ { failing, lost }, restoring }, busy }
 *          Діаграма — docs/statecharts/sensor.puml.
 */
#include "ao.h"
#include "app_io.h"
#include "imath.h"
#include "meas.h"
#include "motion.h"
#include "selftest.h"

#define MOTION_STEP_MG 100 /* стрибок прискорення між семплами = «рух IMU виявлено» (FR-03, FR-11) */
#define IMU_RECOVER_MS 100u /* як часто скидати контролер I2C, поки сенсор втрачений */

typedef enum { JOB_ST = 0, JOB_CAP_I2C, JOB_CAP_ANOMALY } sensor_job_t;

typedef struct {
  QActive super;
  QTimeEvt tick;    /* TICK: період IMU */
  QTimeEvt timeout; /* TIMEOUT: старт MPU після скидання, паузи cap */
  const app_hw_t *hw;
  QEQueue deferQ;   /* запити до шини, що прийшли під час busy */
  QEvtPtr deferSto[2];
  motion_t motion;
  int32_t accel_prev[3];
  uint32_t period_us;
  uint32_t prev;    /* такти попереднього відліку: dt для злиття, як у ЛР4 */
  uint32_t fail_ms;
  int32_t cal_sum[3];
  uint16_t cal_left;
  uint8_t lost;          /* для STATUS і Servo; стани bad/lost — у машині */
  uint8_t boot_reported;
  uint8_t running;       /* TICK запущено (після READY) */
  uint8_t job, step;     /* busy: що виконується і який крок */
  StEvt *st;             /* busy, JOB_ST: подія ланцюжка самотесту, ще не надіслана далі */
  uint8_t cap_who, cap_v;
  dev_status_t cap_st;
#if APP_SCN == SCN_FAULTS || APP_SCN == SCN_MUTEX
  uint32_t inv_t0; /* інверсія: запит до власника ресурсу, мкс */
  uint8_t inv_kind;
#endif
} Sensor;

static Sensor l_sensor;
QActive *const AO_Sensor = &l_sensor.super;

static QState Sensor_initial(Sensor *const me, void const *const par);
static QState Sensor_sensor(Sensor *const me, QEvt const *const e);
static QState Sensor_on(Sensor *const me, QEvt const *const e);
static QState Sensor_ok(Sensor *const me, QEvt const *const e);
static QState Sensor_tracking(Sensor *const me, QEvt const *const e);
static QState Sensor_calibrating(Sensor *const me, QEvt const *const e);
static QState Sensor_bad(Sensor *const me, QEvt const *const e);
static QState Sensor_failing(Sensor *const me, QEvt const *const e);
static QState Sensor_lost(Sensor *const me, QEvt const *const e);
static QState Sensor_restoring(Sensor *const me, QEvt const *const e);
static QState Sensor_busy(Sensor *const me, QEvt const *const e);

void Sensor_ctor(const app_hw_t *hw)
{
  Sensor *const me = &l_sensor;
  QActive_ctor(&me->super, Q_STATE_CAST(&Sensor_initial));
  QTimeEvt_ctorX(&me->tick, &me->super, TICK_SIG, 0U);
  QTimeEvt_ctorX(&me->timeout, &me->super, TIMEOUT_SIG, 0U);
  QEQueue_init(&me->deferQ, me->deferSto, Q_DIM(me->deferSto));
  meas_defer_register("Sensor", &me->deferQ);
  me->hw = hw;
  me->period_us = APP_IMU_PERIOD_US;
  motion_reset(&me->motion);
}

static QState Sensor_initial(Sensor *const me, void const *const par)
{
  Q_UNUSED_PAR(par);
  Q_UNUSED_PAR(me);
  return Q_TRAN(&Sensor_on);
}

static void arm_tick(Sensor *const me)
{
  uint32_t t = ao_us_ticks(me->period_us); /* періодична подія: без накопичення похибки, як розклад задачі imu в ЛР4 */
  (void)QTimeEvt_disarm(&me->tick);
  QTimeEvt_armX(&me->tick, t, t);
}

/* ---- Відлік IMU -------------------------------------------------------------------------- */
/** Читання 14 байт. now — такти на початку обробки TICK: джитер міряється тут (§8.1). */
static dev_status_t imu_read(Sensor *const me, uint32_t now, mpu6050_data_t *v)
{
  const app_hw_t *hw = me->hw;
  hw->probe(APP_PROBE_IMU, true);
  meas_jitter(MEAS_JIT_IMU, now);
  mpu6050_raw_t raw;
  uint32_t t0 = hw->cycles();
  dev_status_t st = mpu6050_read_raw(hw->mpu, &raw);
#if APP_SCN == SCN_BLOCK_SENSOR
  bsp_scn_delay(5u); /* §9.3.2: власник шини чекає в обробнику 5 мс — порушення §4.1 п. 2 */
#endif
  meas_add(APP_ST_I2C, hw->cycles() - t0);
  if (st == DEV_OK) {
    mpu6050_convert(&raw, v);
  }
  return st;
}

static void imu_done(Sensor *const me, uint32_t now)
{
  me->hw->probe(APP_PROBE_IMU, false);
  meas_add(APP_ST_IMU, me->hw->cycles() - now);
}

/** Відлік прийнято: рух, оцінка нахилу, подія для Servo. */
static void imu_process(Sensor *const me, uint32_t now, const mpu6050_data_t *v)
{
  const app_hw_t *hw = me->hw;
  if (!me->boot_reported) {
    me->boot_reported = 1;
    ao_print(&me->super, "BOOT,first_imu_us=%lu\r\n", (unsigned long)hw->micros());
  }
  uint8_t motion = 0;
  for (int i = 0; i < 3; i++) {
    int32_t d = v->accel_mg[i] - me->accel_prev[i];
    if (me->motion.started && (d > MOTION_STEP_MG || d < -MOTION_STEP_MG)) {
      motion = 1; /* Servo бере мітку, лише якщо попередній рух уже відпрацьовано (як motion_pending ЛР4) */
    }
    me->accel_prev[i] = v->accel_mg[i];
  }
  if (motion) {
    hw->mark(true); /* MARK: фронт = рух виявлено, спад ставить Servo після оновлення ШІМ (e2e) */
  }
  uint32_t dt_us = (now - me->prev) / g_meas.cyc_per_us; /* перший відлік: motion_fuse обмежує dt */
  me->prev = now;
  motion_fuse(&me->motion, v->accel_mg, v->gyro_mdps, dt_us);
  OrientEvt *o = Q_NEW_X(OrientEvt, 2U, ORIENT_SIG); /* потік даних: втрату рахуємо, а не падаємо */
  if (o != NULL) {
    o->roll_cdeg = me->motion.est.roll_cdeg;
    o->pitch_cdeg = me->motion.est.pitch_cdeg;
    o->t_motion = now;
    o->motion = motion;
    o->lost = 0;
    if (!QACTIVE_POST_X(AO_Servo, &o->super, 2U, &me->super)) {
      meas_inc(&g_meas.orient_lost);
    }
  } else {
    meas_inc(&g_meas.orient_lost);
  }
}

static void imu_fail_start(Sensor *const me)
{
  me->fail_ms = me->hw->time->millis();
  meas_inc(&g_meas.imu_err);
}

/** TICK у стані ok: відлік і обробка; false — сенсор не відповів (imu_done уже викликано). */
static bool ok_sample(Sensor *const me, uint32_t now, mpu6050_data_t *v)
{
  if (imu_read(me, now, v) != DEV_OK) {
    imu_fail_start(me);
    imu_done(me, now);
    return false;
  }
  imu_process(me, now, v);
  return true;
}

static void cal_start(Sensor *const me)
{
  me->cal_sum[0] = me->cal_sum[1] = me->cal_sum[2] = 0;
  me->cal_left = APP_CAL_SAMPLES;
  ao_print(&me->super, "CAL,start\r\n");
}

/** Повернення в on: втрачений сенсор лишається втраченим, незавершене калібрування триває. */
static QState back_on(Sensor *const me)
{
  if (me->lost) {
    return Q_TRAN(&Sensor_lost);
  }
  return me->cal_left != 0u ? Q_TRAN(&Sensor_calibrating) : Q_TRAN(&Sensor_tracking);
}

#if APP_CAP
/* ---- Транзакції ЛР2 для логічного аналізатора (cap i2c, cap anomaly) ----------------------- */
static void hex_str(char *out, const uint8_t *b, unsigned n)
{
  for (unsigned i = 0; i < n; i++) {
    app_format(out + 2u * i, 3u, "%02X", b[i]);
  }
  out[2u * n] = '\0';
}

/** Один крок cap; true — послідовність закінчена. Паузи між кроками — TIMEOUT 1 мс, а не delay_ms. */
static bool cap_step(Sensor *const me)
{
  const app_hw_t *hw = me->hw;
  const uint8_t reg_who = MPU6050_REG_WHO_AM_I;
  uint8_t v = 0;
  dev_status_t st;
  if (me->job == JOB_CAP_I2C) {
    if (me->step == 0u) {
      hw->mark(true); /* фронт MARK: подія в прошивці перед зверненням до шини */
      me->cap_st = hw->i2c->write_read(hw->i2c->ctx, MPU6050_ADDR_AD0_LOW, &reg_who, 1, &me->cap_who, 1);
      hw->mark(false);
      return false;
    }
    const uint8_t reg_acc = MPU6050_REG_ACCEL_XOUT_H;
    uint8_t raw_bytes[MPU6050_BURST_LEN] = { 0 };
    hw->mark(true);
    st = hw->i2c->write_read(hw->i2c->ctx, MPU6050_ADDR_AD0_LOW, &reg_acc, 1, raw_bytes, sizeof raw_bytes);
    hw->mark(false);
    mpu6050_raw_t raw;
    mpu6050_data_t d;
    mpu6050_parse(raw_bytes, &raw);
    mpu6050_convert(&raw, &d);
    ao_print(&me->super, "CAP,i2c,who_am_i=0x%02X,st=%s\r\n", me->cap_who, dev_status_str(me->cap_st));
    char hex[2u * MPU6050_BURST_LEN + 1u];
    hex_str(hex, raw_bytes, sizeof raw_bytes);
    ao_print(&me->super, "CAP,i2c,burst=%s,st=%s\r\n", hex, dev_status_str(st));
    ao_print(&me->super, "CAP,i2c,acc_mg=%ld/%ld/%ld,temp_cdeg=%ld,gyro_mdps=%ld/%ld/%ld\r\n",
             (long)d.accel_mg[0], (long)d.accel_mg[1], (long)d.accel_mg[2], (long)d.temp_cdeg,
             (long)d.gyro_mdps[0], (long)d.gyro_mdps[1], (long)d.gyro_mdps[2]);
    return true;
  }
  if (me->step == 0u) { /* 1) неіснуюча адреса: AD0=1 -> 0x69, на стенді AD0=0 -> очікуємо NACK */
    hw->mark(true);
    st = hw->i2c->write_read(hw->i2c->ctx, MPU6050_ADDR_AD0_HIGH, &reg_who, 1, &v, 1);
    hw->mark(false);
    ao_print(&me->super, "CAP,anomaly,step=wrong_addr,addr=0x69,st=%s\r\n", dev_status_str(st));
    return false;
  }
  /* 2) HAL_I2C_Mem_Read (repeated START) — у симуляторі шина зависає після байта регістра */
  hw->mark(true);
  st = hw->i2c_mem_read_restart(MPU6050_ADDR_AD0_LOW, reg_who, &v);
  hw->mark(false);
  ao_print(&me->super, "CAP,anomaly,step=mem_read_restart,val=0x%02X,st=%s\r\n", v, dev_status_str(st));
  /* 3) звичайне читання до відновлення — шина зайнята */
  v = 0;
  st = hw->i2c->write_read(hw->i2c->ctx, MPU6050_ADDR_AD0_LOW, &reg_who, 1, &v, 1);
  ao_print(&me->super, "CAP,anomaly,step=read_before_recover,val=0x%02X,st=%s\r\n", v, dev_status_str(st));
  /* 4) відновлення периферії і повторне читання */
  hw->i2c_recover();
  hw->mark(true);
  v = 0;
  st = hw->i2c->write_read(hw->i2c->ctx, MPU6050_ADDR_AD0_LOW, &reg_who, 1, &v, 1);
  hw->mark(false);
  ao_print(&me->super, "CAP,anomaly,step=read_after_recover,val=0x%02X,st=%s\r\n", v, dev_status_str(st));
  return true;
}

#endif /* APP_CAP */

/* ---- Стани ------------------------------------------------------------------------------- */
/* sensor: запити до власника I2C1 і поля STATUS — у будь-якому стані */
#if APP_SCN == SCN_FAULTS
static QEvt const invReqEvt = QEVT_INITIALIZER(INV_REQ_SIG);
#endif

static QState Sensor_sensor(Sensor *const me, QEvt const *const e)
{
  const app_hw_t *hw = me->hw;
  switch (e->sig) {
#if APP_SCN == SCN_FAULTS || APP_SCN == SCN_MUTEX
    case INV_SIG: /* інверсія: Sensor — клієнт ресурсу Traj; час від запиту до відповіді */
      me->inv_t0 = hw->micros();
      me->inv_kind = (uint8_t)Q_EVT_CAST(StampEvt)->t;
#if APP_SCN == SCN_FAULTS
      QACTIVE_POST(AO_Traj, &invReqEvt, &me->super);
      return Q_HANDLED();
    case INV_DONE_SIG:
#else /* §9.3.1: напряму під м'ютексом чи семафором — блокування в обробнику, як cli у ЛР4 */
      (void)bsp_scn_take(me->inv_kind ? SCN_RES_MUTEX : SCN_RES_SEM, UINT32_MAX);
      bsp_scn_give(me->inv_kind ? SCN_RES_MUTEX : SCN_RES_SEM);
#endif
      ao_print(&me->super, "INV,kind=%s,hold_us=%lu,medium_us=%lu,wait_us=%lu\r\n",
#if APP_SCN == SCN_FAULTS
               me->inv_kind ? "ao_ceiling" : "ao_own_prio",
#else
               me->inv_kind ? "mutex" : "binsem",
#endif
               (unsigned long)SCN_INV_HOLD_MS * 1000u, (unsigned long)SCN_INV_MEDIUM_MS * 1000u,
               (unsigned long)(hw->micros() - me->inv_t0));
      return Q_HANDLED();
#endif
    case READY_SIG: /* старт вимірів після READY, як задача imu ЛР4 після app_init */
      me->running = 1;
      arm_tick(me);
      if (hw->mpu->who_am_i != MPU6050_WHO_AM_I_VALUE) {
        me->lost = 1; /* сенсор не готовий після самотесту: FR-10 відновить роботу */
        me->fail_ms = hw->time->millis();
        return Q_TRAN(&Sensor_lost);
      }
      return Q_HANDLED();
    case STATUS_SIG: {
      StatusEvt *s = AO_CLONE(StatusEvt, e);
      s->pitch_cdeg = me->motion.est.pitch_cdeg;
      s->roll_cdeg = me->motion.est.roll_cdeg;
      s->imu_lost = me->lost;
      QACTIVE_POST(AO_Servo, &s->super, &me->super);
      return Q_HANDLED();
    }
    case ST_SIG: /* самотест MPU: скидання, MPU6050_STARTUP_MS часовою подією, перевірка */
      me->st = AO_CLONE(StEvt, e);
      if (!st_mpu_begin(&me->super, hw, me->st)) {
        QACTIVE_POST(AO_Traj, &me->st->super, &me->super);
        return Q_HANDLED();
      }
      me->job = JOB_ST;
      return Q_TRAN(&Sensor_busy);
    case CMD_SIG: {
      const cli_cmd_t *c = &Q_EVT_CAST(CmdEvt)->cmd;
      if (c->id == CLI_CAL) {
        cal_start(me);
      } else if (c->id == CLI_RATE) {
        if (c->value < 10 || c->value > 2000) {
          ao_print(&me->super, "ERR,rate\r\n");
          return Q_HANDLED();
        }
        /* часова подія рахує цілими тіками: період округлюється до тіку, як у ЛР4 */
        me->period_us = ao_us_ticks(1000000u / (uint32_t)c->value) * g_tick_us;
        meas_reset(me->period_us);
        if (me->running) {
          arm_tick(me);
        }
        ao_print(&me->super, "RATE,hz=%ld,period_us=%lu\r\n", (long)c->value, (unsigned long)me->period_us);
      }
#if APP_CAP
      else { /* cap i2c | cap anomaly */
        me->job = c->id == CLI_CAP_I2C ? JOB_CAP_I2C : JOB_CAP_ANOMALY;
        ao_print(&me->super, "CAP,%s,BEGIN\r\n", c->id == CLI_CAP_I2C ? "i2c" : "anomaly");
        return Q_TRAN(&Sensor_busy);
      }
#endif
      return Q_HANDLED();
    }
    default:
      break;
  }
  return Q_SUPER(&QHsm_top);
}

static QState Sensor_on(Sensor *const me, QEvt const *const e)
{
  switch (e->sig) {
    case Q_ENTRY_SIG:
      (void)QActive_recall(&me->super, &me->deferQ); /* запит, що чекав кінця busy */
      return Q_HANDLED();
    case Q_INIT_SIG:
      return back_on(me);
    default:
      break;
  }
  return Q_SUPER(&Sensor_sensor);
}

/* ok: сенсор відповідає; помилка читання -> failing */
static QState Sensor_ok(Sensor *const me, QEvt const *const e)
{
  switch (e->sig) {
    case CMD_SIG:
      if (Q_EVT_CAST(CmdEvt)->cmd.id == CLI_CAL) {
        cal_start(me);
        return Q_TRAN(&Sensor_calibrating);
      }
      break;
    case TICK_SIG: { /* tracking: відлік, рух, нахил; calibrating обробляє TICK сам */
      uint32_t now = me->hw->cycles();
      mpu6050_data_t v;
#if APP_SCN == SCN_MUTEX /* §9.3.1: шина під м'ютексом, як imu у ЛР4: ≤ 2 мс, інакше відлік пропущено */
      if (!bsp_scn_take(SCN_RES_BUS, 2u)) {
        meas_inc(&g_meas.i2c_busy);
        return Q_HANDLED();
      }
      bool ok = ok_sample(me, now, &v);
      bsp_scn_give(SCN_RES_BUS);
      if (!ok) {
#else
      if (!ok_sample(me, now, &v)) {
#endif
        return Q_TRAN(&Sensor_failing);
      }
      imu_done(me, now);
      return Q_HANDLED();
    }
    default:
      break;
  }
  return Q_SUPER(&Sensor_on);
}

static QState Sensor_tracking(Sensor *const me, QEvt const *const e)
{
  Q_UNUSED_PAR(e);
  return Q_SUPER(&Sensor_ok);
}

/* calibrating: 200 відліків нерухомо -> зсув гіроскопа і нуль нахилу */
static QState Sensor_calibrating(Sensor *const me, QEvt const *const e)
{
  if (e->sig != TICK_SIG) {
    return Q_SUPER(&Sensor_ok);
  }
  uint32_t now = me->hw->cycles();
  mpu6050_data_t v;
  if (!ok_sample(me, now, &v)) {
    return Q_TRAN(&Sensor_failing); /* калібрування продовжиться після відновлення (cal_left) */
  }
  for (int i = 0; i < 3; i++) {
    me->cal_sum[i] += v.gyro_mdps[i];
  }
  QState r = Q_HANDLED();
  if (--me->cal_left == 0u) {
    for (int i = 0; i < 3; i++) {
      me->motion.gyro_bias[i] = idiv32(me->cal_sum[i], APP_CAL_SAMPLES);
    }
    orient_t acc;
    orient_from_accel(v.accel_mg, &acc);
    me->motion.zero = acc;
    me->motion.started = 0;
    ao_print(&me->super, "CAL,done,pitch0_cdeg=%ld,roll0_cdeg=%ld,gyro_bias_mdps=%ld/%ld/%ld\r\n",
             (long)acc.pitch_cdeg, (long)acc.roll_cdeg, (long)me->motion.gyro_bias[0],
             (long)me->motion.gyro_bias[1], (long)me->motion.gyro_bias[2]);
    r = Q_TRAN(&Sensor_tracking);
  }
  imu_done(me, now);
  return r;
}

/* bad: читання не вдається; кожні 100 мс — скидання контролера I2C (затиснутий SDA, сценарій 6.2.4) */
static QState Sensor_bad(Sensor *const me, QEvt const *const e)
{
  if (e->sig != TICK_SIG) {
    return Q_SUPER(&Sensor_on);
  }
  const app_hw_t *hw = me->hw;
  uint32_t now = hw->cycles();
  mpu6050_data_t v;
  if (imu_read(me, now, &v) == DEV_OK) {
    if (me->lost) {
      imu_done(me, now);
      return Q_TRAN(&Sensor_restoring); /* сенсор міг втратити живлення: регістри скинуті */
    }
    imu_process(me, now, &v);
    imu_done(me, now);
    return me->cal_left != 0u ? Q_TRAN(&Sensor_calibrating) : Q_TRAN(&Sensor_tracking);
  }
  meas_inc(&g_meas.imu_err);
  uint32_t ms = hw->time->millis();
  QState r = Q_HANDLED();
  if (ms - me->fail_ms > APP_IMU_LOST_MS) {
    if (!me->lost) { /* FR-10: понад 100 мс без відповіді */
      meas_evt(APP_EV_IMU_LOST, hw->micros());
      ao_print(&me->super, "ERR,IMU lost,t_ms=%lu\r\n", (unsigned long)ms);
      r = Q_TRAN(&Sensor_lost);
    }
    me->fail_ms = ms - APP_IMU_LOST_MS + IMU_RECOVER_MS; /* наступне скидання через 100 мс */
    hw->i2c_recover();
  }
  imu_done(me, now);
  return r;
}

static QState Sensor_failing(Sensor *const me, QEvt const *const e)
{
  Q_UNUSED_PAR(e);
  return Q_SUPER(&Sensor_bad);
}

/* lost: FR-10 — серво лишаються в останньому положенні (OrientEvt.lost) */
static QState Sensor_lost(Sensor *const me, QEvt const *const e)
{
  if (e->sig == Q_ENTRY_SIG) {
    me->lost = 1;
    OrientEvt *o = Q_NEW(OrientEvt, ORIENT_SIG);
    o->roll_cdeg = me->motion.est.roll_cdeg;
    o->pitch_cdeg = me->motion.est.pitch_cdeg;
    o->t_motion = 0;
    o->motion = 0;
    o->lost = 1;
    QACTIVE_POST(AO_Servo, &o->super, &me->super);
    return Q_HANDLED();
  }
  return Q_SUPER(&Sensor_bad);
}

/* restoring: сенсор знову відповідає — скидання і MPU6050_STARTUP_MS до конфігурації */
static QState Sensor_restoring(Sensor *const me, QEvt const *const e)
{
  const app_hw_t *hw = me->hw;
  switch (e->sig) {
    case Q_ENTRY_SIG:
      (void)mpu6050_reset(hw->mpu);
      QTimeEvt_armX(&me->timeout, ao_ms(MPU6050_STARTUP_MS), 0U);
      return Q_HANDLED();
    case Q_EXIT_SIG:
      (void)QTimeEvt_disarm(&me->timeout);
      return Q_HANDLED();
    case TICK_SIG:
      return Q_HANDLED(); /* регістри ще не налаштовані: відлік пропускається */
    case TIMEOUT_SIG:
      (void)mpu6050_configure(hw->mpu);
      motion_reset(&me->motion);
      me->lost = 0;
      meas_evt(APP_EV_IMU_RESTORED, hw->micros());
      ao_print(&me->super, "IMU,restored,t_ms=%lu\r\n", (unsigned long)hw->time->millis());
      return back_on(me);
    default:
      break;
  }
  return Q_SUPER(&Sensor_on);
}

/* busy: шиною користується самотест або cap; відліки пропускаються, як при зайнятому м'ютексі I2C у ЛР4 */
static QState Sensor_busy(Sensor *const me, QEvt const *const e)
{
  switch (e->sig) {
    case Q_ENTRY_SIG:
      me->step = 0;
#if APP_CAP
      if (me->job != JOB_ST) {
        (void)cap_step(me);
      }
#endif
      QTimeEvt_armX(&me->timeout, me->job == JOB_ST ? ao_ms(MPU6050_STARTUP_MS) : ao_ms(1u), 0U);
      return Q_HANDLED();
    case Q_EXIT_SIG:
      (void)QTimeEvt_disarm(&me->timeout);
      return Q_HANDLED();
    case TICK_SIG:
      meas_inc(&g_meas.i2c_busy);
      return Q_HANDLED();
    case TIMEOUT_SIG:
      me->step++;
      if (me->job == JOB_ST) {
        st_mpu_finish(&me->super, me->hw, me->st);
        QACTIVE_POST(AO_Traj, &me->st->super, &me->super); /* далі W25Q64 */
        me->st = NULL;
      }
#if APP_CAP
      else {
        (void)cap_step(me);
        ao_print(&me->super, "CAP,%s,END\r\n", me->job == JOB_CAP_I2C ? "i2c" : "anomaly");
      }
#endif
      return Q_TRAN(&Sensor_on);
    case ST_SIG:
    case CMD_SIG: /* шина зайнята попереднім запитом: виконати після нього, як чекання м'ютекса I2C */
      if (!QActive_defer(&me->super, &me->deferQ, e)) {
        meas_inc(&g_meas.lost_defer);
      }
      return Q_HANDLED();
    default:
      break;
  }
  return Q_SUPER(&Sensor_sensor);
}
