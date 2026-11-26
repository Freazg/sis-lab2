/**
 * @file    servo_ao.c
 * @brief   AO Servo (пріоритет 4, задача servo ЛР4): період 20 мс (FR-04), стеження за нахилом з обмеженням
 *          швидкості (FR-05), семпли запису (FR-07) і відтворення. Власник TIM3 (ШІМ обох приводів).
 *            servo ⊃ { following ⊃ { recording }, holding, playing, capping }
 *          Діаграма — docs/statecharts/servo.puml.
 */
#include "ao.h"
#include "imath.h"
#include "meas.h"
#include "motion.h"
#include "selftest.h"

#define CAP_PWM_HOLD_MS 100u /* 5 періодів ШІМ на кожне значення */

typedef struct {
  QActive super;
  QTimeEvt tick;    /* TICK: 20 мс */
  QTimeEvt timeout; /* TIMEOUT: утримання кроку cap pwm */
  const app_hw_t *hw;
  int32_t roll_cdeg, pitch_cdeg; /* останній відлік Sensor */
  uint32_t t_motion;
  uint8_t imu_lost;
  uint8_t mode;           /* останній MODE від Controller: куди повернутись після cap pwm */
  uint8_t motion_pending; /* рух виявлено, ШІМ ще не оновлено (e2e, FR-03) */
  uint8_t running;
  uint8_t n_next;         /* playing: скільки семплів від Traj уже чекає (до PLAY_AHEAD) */
  int16_t next[2][2];     /* playing: черга семплів наперед — pan, tilt */
  uint8_t cap_i;
} Servo;

static Servo l_servo;
QActive *const AO_Servo = &l_servo.super;

static QState Servo_initial(Servo *const me, void const *const par);
static QState Servo_servo(Servo *const me, QEvt const *const e);
static QState Servo_following(Servo *const me, QEvt const *const e);
static QState Servo_recording(Servo *const me, QEvt const *const e);
static QState Servo_holding(Servo *const me, QEvt const *const e);
static QState Servo_playing(Servo *const me, QEvt const *const e);
#if APP_CAP
static QState Servo_capping(Servo *const me, QEvt const *const e);
#endif

void Servo_ctor(const app_hw_t *hw)
{
  Servo *const me = &l_servo;
  QActive_ctor(&me->super, Q_STATE_CAST(&Servo_initial));
  QTimeEvt_ctorX(&me->tick, &me->super, TICK_SIG, 0U);
  QTimeEvt_ctorX(&me->timeout, &me->super, TIMEOUT_SIG, 0U);
  me->hw = hw;
  me->mode = APP_MODE_HOLD;
}

static QState Servo_initial(Servo *const me, void const *const par)
{
  Q_UNUSED_PAR(par);
  servo_set_limits(me->hw->servo_pan, 10, 170); /* FR-04: межі за замовчуванням */
  servo_set_limits(me->hw->servo_tilt, 10, 170);
  servo_set_deg(me->hw->servo_pan, 90);
  servo_set_deg(me->hw->servo_tilt, 90);
  return Q_TRAN(&Servo_holding);
}

/** Початок кожного TICK: джитер; повертає такти для STAT servo. */
static uint32_t tick_begin(Servo *const me)
{
  uint32_t now = me->hw->cycles();
  meas_jitter(MEAS_JIT_SERVO, now);
  return now;
}

static void set_both(Servo *const me, int32_t pan_cdeg, int32_t tilt_cdeg)
{
  const app_hw_t *hw = me->hw;
  hw->probe(APP_PROBE_PWM, true);
  servo_set_cdeg(hw->servo_pan, pan_cdeg);
  servo_set_cdeg(hw->servo_tilt, tilt_cdeg);
  hw->probe(APP_PROBE_PWM, false);
}

/** LIVE і REC: нахил -> кут з мертвою зоною і обмеженням швидкості (FR-05). */
static void follow(Servo *const me, uint32_t now)
{
  const app_hw_t *hw = me->hw;
  if (!me->imu_lost) { /* FR-10: серво лишаються в останньому положенні */
    /* FR-05: за один період 20 мс не більше 300 °/с × 20 мс = 6° */
    int32_t max_step = (int32_t)(((uint64_t)MOTION_MAX_RATE_CDPS * APP_SERVO_PERIOD_US) / 1000000u);
    int32_t pan = motion_slew(hw->servo_pan->angle_cdeg, motion_to_servo_cdeg(me->roll_cdeg),
                              MOTION_DEADZONE_CDEG, max_step);
    int32_t tilt = motion_slew(hw->servo_tilt->angle_cdeg, motion_to_servo_cdeg(me->pitch_cdeg),
                               MOTION_DEADZONE_CDEG, max_step);
    bool changed = pan != hw->servo_pan->angle_cdeg || tilt != hw->servo_tilt->angle_cdeg;
    set_both(me, pan, tilt);
    if (changed && me->motion_pending) {
      meas_add(APP_ST_E2E, hw->cycles() - me->t_motion);
      me->motion_pending = 0;
      hw->mark(false);
    }
  }
  meas_add(APP_ST_SERVO, hw->cycles() - now);
}

static QState goto_mode(Servo *const me)
{
  if (me->mode == APP_MODE_LIVE) {
    return Q_TRAN(&Servo_following);
  }
  if (me->mode == APP_MODE_REC) {
    return Q_TRAN(&Servo_recording);
  }
  return me->mode == APP_MODE_PLAY ? Q_TRAN(&Servo_playing) : Q_TRAN(&Servo_holding);
}

static void play_next(Servo *const me, uint32_t t_us)
{
  Q_UNUSED_PAR(me); /* відправник потрібен лише QS */
  StampEvt *n = Q_NEW(StampEvt, PLAY_NEXT_SIG);
  n->t = t_us;
  QACTIVE_POST(AO_Traj, &n->super, &me->super);
}

/* Семплів наперед у PLAY: читання сторінки флеш у Traj (пріоритет 2) — ≈ 15 мс процесорного часу в моделі, а з
 * витісненнями старшими AO довше за період 20 мс. З одним семплом наперед Servo пропускав період на кожній межі
 * сторінки (+490 мс на 60 с, журнал проблем ЛР5) */
#define PLAY_AHEAD 2u

static QState Servo_servo(Servo *const me, QEvt const *const e)
{
  const app_hw_t *hw = me->hw;
  switch (e->sig) {
    case MODE_SIG: { /* режим задає Controller */
      if (!me->running) { /* перший MODE — після READY: старт періоду, як задача servo ЛР4 */
        me->running = 1;
        QTimeEvt_armX(&me->tick, ao_us_ticks(APP_SERVO_PERIOD_US), ao_us_ticks(APP_SERVO_PERIOD_US));
      }
      me->mode = Q_EVT_CAST(ModeEvt)->mode;
      return goto_mode(me);
    }
    case ORIENT_SIG: {
      OrientEvt const *o = Q_EVT_CAST(OrientEvt);
      me->roll_cdeg = o->roll_cdeg;
      me->pitch_cdeg = o->pitch_cdeg;
      me->imu_lost = o->lost;
      if (o->motion && !me->motion_pending) { /* наступна мітка — лише після оновлення ШІМ */
        me->motion_pending = 1;
        me->t_motion = o->t_motion;
      }
      return Q_HANDLED();
    }
    case TICK_SIG: { /* holding, capping: лише джитер і STAT servo */
      uint32_t now = tick_begin(me); /* окремо: порядок обчислення операндів «-» у C не визначений */
      meas_add(APP_ST_SERVO, hw->cycles() - now);
      return Q_HANDLED();
    }
    case PLAY_SAMPLE_SIG: /* запізнілий семпл після виходу з PLAY */
      return Q_HANDLED();
    case CMD_SIG: {
      const cli_cmd_t *c = &Q_EVT_CAST(CmdEvt)->cmd;
      if (c->id == CLI_SERVO) {
        servo_t *s = c->servo_index == 0 ? hw->servo_pan : hw->servo_tilt;
        uint32_t us = servo_set_deg(s, c->value);
        ao_print(&me->super, "SERVO,%s,deg=%lu,pulse_us=%lu\r\n", c->servo_index == 0 ? "pan" : "tilt",
                 (unsigned long)s->angle_deg, (unsigned long)us);
      } else if (c->id == CLI_LIMITS) {
        if (c->value < 0 || c->value2 > 180 || c->value >= c->value2) {
          ao_print(&me->super, "ERR,limits\r\n");
        } else {
          servo_set_limits(hw->servo_pan, (uint32_t)c->value, (uint32_t)c->value2);
          servo_set_limits(hw->servo_tilt, (uint32_t)c->value, (uint32_t)c->value2);
          ao_print(&me->super, "LIMITS,min=%ld,max=%ld\r\n", (long)c->value, (long)c->value2);
        }
      }
#if APP_CAP
      else { /* cap pwm */
        ao_print(&me->super, "CAP,pwm,BEGIN\r\n");
        return Q_TRAN(&Servo_capping);
      }
#endif
      return Q_HANDLED();
    }
    case ST_SIG: { /* самотест обох приводів, далі LED і B1 у Controller */
      StEvt *r = AO_CLONE(StEvt, e);
      st_check_servo(&me->super, hw, r, "TIM3_CH1", hw->servo_pan);
      st_check_servo(&me->super, hw, r, "TIM3_CH2", hw->servo_tilt);
      QACTIVE_POST(AO_Controller, &r->super, &me->super);
      return Q_HANDLED();
    }
    case STATUS_SIG: {
      StatusEvt *s = AO_CLONE(StatusEvt, e);
      s->pan_cdeg = hw->servo_pan->angle_cdeg;
      s->tilt_cdeg = hw->servo_tilt->angle_cdeg;
      QACTIVE_POST(AO_Traj, &s->super, &me->super);
      return Q_HANDLED();
    }
    default:
      break;
  }
  return Q_SUPER(&QHsm_top);
}

/* following: LIVE */
static QState Servo_following(Servo *const me, QEvt const *const e)
{
  if (e->sig == TICK_SIG) {
    follow(me, tick_begin(me));
    return Q_HANDLED();
  }
  return Q_SUPER(&Servo_servo);
}

/* recording: REC — те саме стеження плюс семпл 50 Гц для Traj (FR-07): кут, щойно виставлений на серво */
static QState Servo_recording(Servo *const me, QEvt const *const e)
{
  if (e->sig != TICK_SIG) {
    return Q_SUPER(&Servo_following);
  }
  const app_hw_t *hw = me->hw;
  follow(me, tick_begin(me));
  SampleEvt *s = Q_NEW_X(SampleEvt, 2U, REC_SAMPLE_SIG); /* Servo не чекає: семпл втрачено, лічильник */
  if (s != NULL) {
    s->pan = (int16_t)idiv32(hw->servo_pan->angle_cdeg, 10u);
    s->tilt = (int16_t)idiv32(hw->servo_tilt->angle_cdeg, 10u);
    if (QACTIVE_POST_X(AO_Traj, &s->super, 2U, &me->super)) {
      return Q_HANDLED();
    }
  }
  meas_inc(&g_meas.rec_lost);
  return Q_HANDLED();
}

/* holding: HOLD — приводи стоять */
static QState Servo_holding(Servo *const me, QEvt const *const e)
{
  Q_UNUSED_PAR(e);
  return Q_SUPER(&Servo_servo);
}

/* playing: PLAY — на кожному TICK семпл, який Traj надіслав заздалегідь, і запит наступного */
static QState Servo_playing(Servo *const me, QEvt const *const e)
{
  const app_hw_t *hw = me->hw;
  switch (e->sig) {
    case Q_ENTRY_SIG:
      me->n_next = 0;
      for (unsigned i = 0; i < PLAY_AHEAD; i++) {
        play_next(me, 0u); /* перші семпли — до першого TICK */
      }
      return Q_HANDLED();
    case PLAY_SAMPLE_SIG:
      if (me->n_next < PLAY_AHEAD) {
        me->next[me->n_next][0] = Q_EVT_CAST(SampleEvt)->pan;
        me->next[me->n_next][1] = Q_EVT_CAST(SampleEvt)->tilt;
        me->n_next++;
      }
      return Q_HANDLED();
    case TICK_SIG: {
      uint32_t now = tick_begin(me);
      meas_add(APP_ST_SERVO, hw->cycles() - now);
      if (me->n_next != 0u) {
        uint32_t t0 = hw->cycles();
        set_both(me, (int32_t)me->next[0][0] * 10, (int32_t)me->next[0][1] * 10);
        me->next[0][0] = me->next[1][0];
        me->next[0][1] = me->next[1][1];
        me->n_next--;
        play_next(me, hw->micros());
        meas_add(APP_ST_PLAY, hw->cycles() - t0);
      }
      return Q_HANDLED();
    }
    default:
      break;
  }
  return Q_SUPER(&Servo_servo);
}

#if APP_CAP
/* capping: cap pwm — три пари кутів по 100 мс для логічного аналізатора (ЛР2) */
static void cap_set(Servo *const me)
{
  static const int32_t seq[][2] = { { 0, 45 }, { 90, 90 }, { 180, 135 } };
  const app_hw_t *hw = me->hw;
  hw->mark(true);
  uint32_t p = servo_set_deg(hw->servo_pan, seq[me->cap_i][0]);
  uint32_t t = servo_set_deg(hw->servo_tilt, seq[me->cap_i][1]);
  hw->mark(false);
  ao_print(&me->super, "CAP,pwm,pan_deg=%ld,pan_us=%lu,tilt_deg=%ld,tilt_us=%lu\r\n", (long)seq[me->cap_i][0],
           (unsigned long)p, (long)seq[me->cap_i][1], (unsigned long)t);
  QTimeEvt_armX(&me->timeout, ao_ms(CAP_PWM_HOLD_MS), 0U);
}

static QState Servo_capping(Servo *const me, QEvt const *const e)
{
  switch (e->sig) {
    case Q_ENTRY_SIG:
      me->cap_i = 0;
      cap_set(me);
      return Q_HANDLED();
    case Q_EXIT_SIG:
      (void)QTimeEvt_disarm(&me->timeout);
      return Q_HANDLED();
    case TIMEOUT_SIG:
      if (++me->cap_i < 3u) {
        cap_set(me);
        return Q_HANDLED();
      }
      ao_print(&me->super, "CAP,pwm,END\r\n");
      return goto_mode(me);
    case MODE_SIG: /* послідовність не переривається: режим застосується після неї */
      me->mode = Q_EVT_CAST(ModeEvt)->mode;
      return Q_HANDLED();
    default:
      break;
  }
  return Q_SUPER(&Servo_servo);
}
#endif /* APP_CAP */
