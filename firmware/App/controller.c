/**
 * @file    controller.c
 * @brief   AO Controller (пріоритет 6, задача btn ЛР4): реакція на B1, режими LIVE/HOLD/REC/PLAY (FR-06),
 *          власник кнопки і світлодіодів. Ієрархічна машина:
 *            active ⊃ { booting, idle ⊃ { live, hold }, starting, rec, play }
 *          BUTTON обробляє суперстан active (вимірювання реакції, брязкіт) і ставить собі NEXT на початок
 *          черги; NEXT обробляють підстани — це і є зміна режиму. REC і PLAY потребують флеш, тож ідуть
 *          запитом до власника флеш Traj; поки відповіді немає (starting), NEXT і команди режиму
 *          відкладаються (QActive_defer). Діаграма — docs/statecharts/controller.puml.
 */
#include "ao.h"
#include "meas.h"
#include "selftest.h"

typedef struct {
  QActive super;
  QTimeEvt debounce; /* опитування відпускання B1 кожні 20 мс */
  const app_hw_t *hw;
  QEQueue deferQ;
  QEvtPtr deferSto[4];
  uint8_t mode;     /* поточний режим для STATUS */
  uint8_t target;   /* starting: REC або PLAY */
  uint8_t released; /* брязкіт: скільки опитувань поспіль B1 відпущена */
  uint8_t boot;     /* перший вхід у LIVE після старту: потім READY для Console і Sensor */
#if APP_SCN == SCN_FAULTS
  uint32_t starve_t0, starve_n; /* голодування: початок, мс, і скільки подій надіслано собі */
#endif
#if APP_SCN == SCN_SLOW_CTRL
  QTimeEvt work; /* SCN_SIG кожні 100 мс */
#endif
} Controller;

static Controller l_ctrl;
QActive *const AO_Controller = &l_ctrl.super;

static QState Controller_initial(Controller *const me, void const *const par);
static QState Controller_active(Controller *const me, QEvt const *const e);
static QState Controller_booting(Controller *const me, QEvt const *const e);
static QState Controller_idle(Controller *const me, QEvt const *const e);
static QState Controller_live(Controller *const me, QEvt const *const e);
static QState Controller_hold(Controller *const me, QEvt const *const e);
static QState Controller_starting(Controller *const me, QEvt const *const e);
static QState Controller_rec(Controller *const me, QEvt const *const e);
static QState Controller_play(Controller *const me, QEvt const *const e);

static QEvt const nextEvt = QEVT_INITIALIZER(NEXT_SIG);
static QEvt const recStartEvt = QEVT_INITIALIZER(REC_START_SIG);
static QEvt const playStartEvt = QEVT_INITIALIZER(PLAY_START_SIG);
static QEvt const trajStopEvt = QEVT_INITIALIZER(TRAJ_STOP_SIG);
static QEvt const readyEvt = QEVT_INITIALIZER(READY_SIG);

void Controller_ctor(const app_hw_t *hw)
{
  Controller *const me = &l_ctrl;
  QActive_ctor(&me->super, Q_STATE_CAST(&Controller_initial));
  QTimeEvt_ctorX(&me->debounce, &me->super, TIMEOUT_SIG, 0U);
#if APP_SCN == SCN_SLOW_CTRL
  QTimeEvt_ctorX(&me->work, &me->super, SCN_SIG, 0U);
#endif
  QEQueue_init(&me->deferQ, me->deferSto, Q_DIM(me->deferSto));
  meas_defer_register("Ctrl", &me->deferQ);
  me->hw = hw;
  me->mode = APP_MODE_HOLD;
}

static QState Controller_initial(Controller *const me, void const *const par)
{
  Q_UNUSED_PAR(par);
  Q_UNUSED_PAR(me);
#if APP_SCN == SCN_SLOW_CTRL
  QTimeEvt_armX(&me->work, ao_ms(100u), ao_ms(100u));
#endif
  return Q_TRAN(&Controller_booting);
}

/** Вхід у режим: FR-06 LED (LIVE — зелений, REC — червоний, PLAY — обидва, HOLD — жоден), Servo, лог.
 *  Відкладена подія (NEXT або команда режиму з часу starting) повертається на початок черги. */
static QState enter_mode(Controller *const me, app_mode_t m)
{
  const app_hw_t *hw = me->hw;
  me->mode = (uint8_t)m;
  hw->led_set(APP_LED_LIVE, m == APP_MODE_LIVE || m == APP_MODE_PLAY);
  hw->led_set(APP_LED_REC, m == APP_MODE_REC || m == APP_MODE_PLAY);
  ModeEvt *ev = Q_NEW(ModeEvt, MODE_SIG);
  ev->mode = (uint8_t)m;
  QACTIVE_POST(AO_Servo, &ev->super, &me->super);
  meas_evt(APP_EV_MODE, hw->micros());
  ao_print(&me->super, "MODE,%s\r\n", ao_mode_name((uint8_t)m));
  if (me->boot) { /* як app_init ЛР4: MODE,LIVE, потім READY; Sensor починає виміри */
    me->boot = 0;
    QACTIVE_POST(AO_Console, &readyEvt, &me->super);
    QACTIVE_POST(AO_Sensor, &readyEvt, &me->super);
  }
  (void)QActive_recall(&me->super, &me->deferQ);
  return Q_HANDLED();
}

/** Перехід за командою mode live|hold|rec|play; REC і PLAY — через запит до Traj. */
static QState goto_mode(Controller *const me, uint8_t m)
{
  if (m == APP_MODE_LIVE) {
    return Q_TRAN(&Controller_live);
  }
  if (m == APP_MODE_HOLD) {
    return Q_TRAN(&Controller_hold);
  }
  me->target = m;
  return Q_TRAN(&Controller_starting);
}

static bool is_mode_cmd(QEvt const *const e)
{
  cli_cmd_id_t id = Q_EVT_CAST(CmdEvt)->cmd.id;
  return id >= CLI_MODE_LIVE && id <= CLI_MODE_PLAY;
}

static QState Controller_active(Controller *const me, QEvt const *const e)
{
  const app_hw_t *hw = me->hw;
  switch (e->sig) {
    case BUTTON_SIG: { /* FR-06: реакція — вимірювання ЛР3 §6.4, брязкіт, NEXT собі першим у черзі */
      uint32_t t0 = hw->cycles();
      hw->probe(APP_PROBE_REACT, true);
      meas_add(APP_ST_BTN_LAT, t0 - Q_EVT_CAST(StampEvt)->t);
      meas_inc(&g_meas.btn_events);
      meas_evt(APP_EV_BTN_PRESS, hw->micros());
      me->released = 0;
      (void)QTimeEvt_disarm(&me->debounce);
      QTimeEvt_armX(&me->debounce, ao_ms(APP_BTN_RELEASE_MS), ao_ms(APP_BTN_RELEASE_MS));
      QACTIVE_POST_LIFO(&me->super, &nextEvt);
      hw->probe(APP_PROBE_REACT, false);
      meas_add(APP_ST_BTN, hw->cycles() - t0);
      return Q_HANDLED();
    }
    case TIMEOUT_SIG: /* B1 має бути відпущена на двох опитуваннях поспіль */
      if (hw->button_pressed()) {
        me->released = 0;
      } else if (++me->released >= 2u) {
        (void)QTimeEvt_disarm(&me->debounce);
        hw->btn_arm(); /* лише тепер ISR знову надсилає BUTTON */
      }
      return Q_HANDLED();
    case CMD_SIG:
      if (is_mode_cmd(e)) {
        return goto_mode(me, (uint8_t)(Q_EVT_CAST(CmdEvt)->cmd.id - CLI_MODE_LIVE));
      }
      ao_print(&me->super, "ERR,busy\r\n"); /* dump, erase: траєкторія пишеться або читається */
      return Q_HANDLED();
    case ST_SIG: { /* самотест: LED і B1, далі FT232RL у Console */
      StEvt *r = AO_CLONE(StEvt, e);
      st_check_leds(&me->super, hw, r);
      st_check_button(&me->super, hw, r);
      QACTIVE_POST(AO_Console, &r->super, &me->super);
      return Q_HANDLED();
    }
    case STATUS_SIG: { /* ланцюжок STATUS: режим, далі Sensor */
      StatusEvt *s = AO_CLONE(StatusEvt, e);
      s->mode = me->mode;
      QACTIVE_POST(AO_Sensor, &s->super, &me->super);
      return Q_HANDLED();
    }
    case PING_SIG:
      g_meas.ping_t1 = hw->cycles(); /* перша дія після перемикання на Controller (ctxsw) */
      return Q_HANDLED();
#if APP_SCN == SCN_FAULTS
    case SCN_SIG: { /* §9.2 голодування: старший AO безперервно надсилає собі подію SCN_STARVE_MS */
      uint32_t now = hw->time->millis();
      if (me->starve_n == 0u) {
        me->starve_t0 = now;
      }
      if (now - me->starve_t0 < SCN_STARVE_MS) {
        me->starve_n++;
        QACTIVE_POST(&me->super, e, &me->super);
        return Q_HANDLED();
      }
      ao_print(&me->super, "STARVE,ao=Ctrl,posts=%lu,ms=%lu\r\n", (unsigned long)me->starve_n,
               (unsigned long)(now - me->starve_t0));
      me->starve_n = 0;
      return Q_HANDLED();
    }
#endif
#if APP_SCN == SCN_SLOW_CTRL
    case SCN_SIG: /* §9.3.3: 30 мс роботи в обробнику без блокування (як обробка SAMPLE_READY у методичці) */
      bsp_scn_busy(30000u);
      return Q_HANDLED();
#endif
    default:
      break;
  }
  return Q_SUPER(&QHsm_top);
}

/* booting: банер, самотест і сканування траєкторії ще йдуть (Console, Traj); NEXT ігнорується */
static QState Controller_booting(Controller *const me, QEvt const *const e)
{
  switch (e->sig) {
    case READY_SIG: /* Traj просканував траєкторію: старт у LIVE */
      me->boot = 1;
      return Q_TRAN(&Controller_live);
    case NEXT_SIG:
      return Q_HANDLED();
    default:
      break;
  }
  return Q_SUPER(&Controller_active);
}

/* idle: режими без флеш. Лише тут дозволено dump і erase (виконує Traj) */
static QState Controller_idle(Controller *const me, QEvt const *const e)
{
  if (e->sig == CMD_SIG && !is_mode_cmd(e)) {
    QACTIVE_POST(AO_Traj, e, &me->super); /* та сама подія без копіювання */
    return Q_HANDLED();
  }
  return Q_SUPER(&Controller_active);
}

static QState Controller_live(Controller *const me, QEvt const *const e)
{
  switch (e->sig) {
    case Q_ENTRY_SIG:
      return enter_mode(me, APP_MODE_LIVE);
    case NEXT_SIG:
      return Q_TRAN(&Controller_hold);
    default:
      break;
  }
  return Q_SUPER(&Controller_idle);
}

static QState Controller_hold(Controller *const me, QEvt const *const e)
{
  switch (e->sig) {
    case Q_ENTRY_SIG:
      return enter_mode(me, APP_MODE_HOLD);
    case NEXT_SIG:
      me->target = APP_MODE_REC;
      return Q_TRAN(&Controller_starting);
    default:
      break;
  }
  return Q_SUPER(&Controller_idle);
}

/* starting: Traj готує флеш до REC (стирання сектора) або PLAY (перша сторінка) */
static QState Controller_starting(Controller *const me, QEvt const *const e)
{
  switch (e->sig) {
    case Q_ENTRY_SIG:
      QACTIVE_POST(AO_Traj, me->target == APP_MODE_REC ? &recStartEvt : &playStartEvt, &me->super);
      return Q_HANDLED();
    case TRAJ_READY_SIG: {
      ModeEvt const *r = Q_EVT_CAST(ModeEvt);
      if (r->mode == APP_MODE_REC) { /* як app_set_mode ЛР4: REC без флеш -> HOLD */
        return r->ok ? Q_TRAN(&Controller_rec) : Q_TRAN(&Controller_hold);
      }
      return r->ok ? Q_TRAN(&Controller_play) : Q_TRAN(&Controller_live); /* PLAY без траєкторії -> LIVE */
    }
    case NEXT_SIG:
      break;
    case CMD_SIG:
      if (is_mode_cmd(e)) {
        break;
      }
      return Q_SUPER(&Controller_active); /* dump, erase: ERR,busy */
    default:
      return Q_SUPER(&Controller_active);
  }
  if (!QActive_defer(&me->super, &me->deferQ, e)) { /* NEXT і mode — після відповіді Traj */
    meas_inc(&g_meas.lost_defer);
  }
  return Q_HANDLED();
}

static QState Controller_rec(Controller *const me, QEvt const *const e)
{
  switch (e->sig) {
    case Q_ENTRY_SIG:
      return enter_mode(me, APP_MODE_REC);
    case Q_EXIT_SIG:
      QACTIVE_POST(AO_Traj, &trajStopEvt, &me->super); /* дописати сторінку, REC,DONE */
      return Q_HANDLED();
    case NEXT_SIG:
      me->target = APP_MODE_PLAY;
      return Q_TRAN(&Controller_starting);
    case TRAJ_END_SIG: /* флеш заповнена або помилка запису */
      return Q_TRAN(&Controller_hold);
    default:
      break;
  }
  return Q_SUPER(&Controller_active);
}

static QState Controller_play(Controller *const me, QEvt const *const e)
{
  switch (e->sig) {
    case Q_ENTRY_SIG:
      return enter_mode(me, APP_MODE_PLAY);
    case Q_EXIT_SIG:
      QACTIVE_POST(AO_Traj, &trajStopEvt, &me->super); /* PLAY,DONE */
      return Q_HANDLED();
    case NEXT_SIG:
      return Q_TRAN(&Controller_live);
    case TRAJ_END_SIG: /* траєкторія закінчилась: HOLD, як у ЛР4 */
      return Q_TRAN(&Controller_hold);
    default:
      break;
  }
  return Q_SUPER(&Controller_active);
}
