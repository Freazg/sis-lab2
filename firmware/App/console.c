/**
 * @file    console.c
 * @brief   AO Console (пріоритет 3, задачі cli і log ЛР4): власник USART2 (консоль) і USART1 (FT232RL).
 *          Рядок команди приходить подією LINE з переривання, текст від інших AO — подіями TEXT; у UART пише
 *          лише Console (методичка §4.1). Передача — на перериваннях: буфер txbuf належить драйверу від
 *          con_tx_start до події TX_DONE, тож Console не чекає прапорця TXE. Поки буфер зайнятий (sending),
 *          нові події відкладаються. Багаторядкові звіти (stats, evt, tasks…) — по рядку на кожен TX_DONE.
 *            console ⊃ { serving ⊃ { booting, running }, sending }
 *          Діаграма — docs/statecharts/console.puml.
 */
#include <stdarg.h>
#include <string.h>

#include "ao.h"
#include "app_io.h"
#include "meas.h"
#include "selftest.h"

#define TXBUF 168u /* найдовший рядок + запас */

typedef enum { REP_NONE = 0, REP_HELP, REP_STATS, REP_HIST, REP_EVT, REP_OS, REP_PERFCAL, REP_CAPUART } rep_t;
typedef enum { AUX_IDLE = 0, AUX_FT232, AUX_CAPUART } aux_job_t;

typedef struct {
  QActive super;
  const app_hw_t *hw;
  QEQueue deferQ;
  QEvtPtr deferSto[12];
  char txbuf[TXBUF];
  char auxbuf[64];
  uint8_t booted;
  /* поточна передача */
  QActive *ack;      /* надіслати TEXT_ACK після TX_DONE */
  uint8_t lat;       /* після TX_DONE записати cmd_latency (рядок STATUS) */
  uint32_t lat_t0;
  /* звіт */
  uint8_t rep, os_id;
  uint16_t part;
  uint32_t evt_first, evt_end;
  uint32_t pc_read, pc_probe, pc_back, pc_t0; /* perfcal */
  /* резервний канал */
  uint8_t aux_job;
  StEvt *st; /* самотест: чекає FT232RL */
#if APP_SCN == SCN_FAULTS || APP_SCN == SCN_MUTEX
  uint8_t inv_kind; /* 1 — fault invmutex, 0 — fault invsem */
  uint16_t hog;     /* кроків роботи середнього пріоритету */
  uint32_t hog_t0;  /* мкс: початок роботи середнього пріоритету */
#endif
} Console;

static Console l_console;
QActive *const AO_Console = &l_console.super;

static QState Console_initial(Console *const me, void const *const par);
static QState Console_console(Console *const me, QEvt const *const e);
static QState Console_serving(Console *const me, QEvt const *const e);
static QState Console_booting(Console *const me, QEvt const *const e);
static QState Console_running(Console *const me, QEvt const *const e);
static QState Console_sending(Console *const me, QEvt const *const e);

static QEvt const textAckEvt = QEVT_INITIALIZER(TEXT_ACK_SIG);
static QEvt const scanEvt = QEVT_INITIALIZER(SCAN_SIG);

#if APP_MEAS
static const char *const stat_names[APP_ST_COUNT] = {
  "cli", "btn", "imu", "servo", "rec", "play", "loop",
  "i2c_read", "flash_prog", "flash_erase", "flash_read",
  "btn_latency", "cmd_latency", "e2e_latency",
};

#endif
#if APP_MEAS && !APP_LEAN
static const char *const evt_names[APP_EV_COUNT] = {
  "boot", "btn_press", "mode", "erase_start", "erase_done", "prog_start", "prog_done",
  "dump_start", "dump_done", "imu_lost", "imu_restored",
};

#endif

static const char *const help_lines[] = {
#if APP_LEAN
  "cmds: scenario build APP_SCN=" SCN_STR(APP_SCN) " (App/scenario.h); hist evt perfcal - main build\r\n",
#else
  "cmds: help selftest status cal dump erase mode live|hold|rec|play limits <a> <b>\r\n",
  "      servo pan|tilt <0..180> cap i2c|spi|pwm|uart|anomaly\r\n",
  "      stats [reset] hist mem evt perfcal rate <hz> reset\r\n",
  "      fault powerloss\r\n",
  "      tasks stack heap ctxsw trace fault invmutex|invsem|starve|qflood qstat\r\n",
#endif
};

void Console_ctor(const app_hw_t *hw)
{
  Console *const me = &l_console;
  QActive_ctor(&me->super, Q_STATE_CAST(&Console_initial));
  QEQueue_init(&me->deferQ, me->deferSto, Q_DIM(me->deferSto));
  meas_defer_register("Console", &me->deferQ);
  me->hw = hw;
}

/* ---- Самотест: Console починає (MCU) і закінчує (FT232RL, SUMMARY) ланцюжок ------------------- */
static void selftest_begin(Console *const me, uint8_t boot)
{
  const app_hw_t *hw = me->hw;
  StEvt *r = Q_NEW(StEvt, ST_SIG);
  r->pass = 0;
  r->fail = 0;
  r->boot = boot;
  hw->mark(true); /* MARK високий на весь самотест, як у ЛР2 */
  ao_print(&me->super, "ST,dev=BEGIN,fw=%s,board=%s\r\n", hw->fw_version, hw->board_name);
  st_check_mcu(&me->super, hw, r);
  QACTIVE_POST(AO_Sensor, &r->super, &me->super); /* далі MPU6050 */
}

/** Передача auxbuf у USART1; кінець — подія AUX_DONE. */
static void aux_start(Console *const me, uint8_t job, int n)
{
  me->aux_job = job;
  me->hw->aux_tx_start(me->auxbuf, (size_t)n < sizeof me->auxbuf ? (size_t)n : sizeof me->auxbuf - 1u);
}

static void aux_done(Console *const me)
{
  const app_hw_t *hw = me->hw;
  if (me->aux_job == AUX_FT232) {
    StEvt *r = me->st;
    st_verdict(&me->super, r, "FT232RL", true, "uart=USART1,baud=115200,tx=%s\r\n", dev_status_str(DEV_OK));
    ao_print(&me->super, "ST,dev=SUMMARY,res=%s,pass=%u,fail=%u\r\n", r->fail ? "FAIL" : "PASS", r->pass, r->fail);
    hw->mark(false);
    if (r->boot) {
      QACTIVE_POST(AO_Traj, &scanEvt, &me->super); /* далі рядок TRAJ і старт у LIVE */
    }
    QF_gc(&r->super); /* копію ланцюжка не надсилали далі: повернути в пул */
    me->st = NULL;
  }
#if APP_CAP
  else if (me->aux_job == AUX_CAPUART) {
    ao_print(&me->super, "CAP,uart,aux_st=%s\r\n", dev_status_str(DEV_OK));
    ao_print(&me->super, "CAP,uart,END\r\n");
  }
#endif
  me->aux_job = AUX_IDLE;
}

/* ---- Звіти: рядок part у txbuf; 0 — звіт закінчено ------------------------------------------ */
static size_t fmt(Console *const me, const char *f, ...) __attribute__((format(printf, 2, 3)));
static size_t fmt(Console *const me, const char *f, ...)
{
  va_list ap;
  va_start(ap, f);
  int n = app_vformat(me->txbuf, sizeof me->txbuf, f, ap);
  va_end(ap);
  return (size_t)n < sizeof me->txbuf ? (size_t)n : sizeof me->txbuf - 1u;
}

#if APP_MEAS
static size_t jitter_line(Console *const me, const char *name, const perf_jitter_t *j)
{
  return fmt(me, "JITTER name=%s period_us=%lu n=%lu min_us=%ld max_us=%ld p99_us=%lu missed=%lu viol=%lu\r\n",
             name, (unsigned long)j->period_us, (unsigned long)j->n, (long)j->min_us, (long)j->max_us,
             (unsigned long)perf_jitter_percentile_us(j, 99), (unsigned long)j->missed, (unsigned long)j->viol);
}

#if !APP_LEAN
static size_t hist_line(Console *const me)
{
  const perf_jitter_t *j = &g_meas.jit[MEAS_JIT_IMU];
  size_t n = fmt(me, "HIST name=imu bin_us=%u", PERF_HIST_BIN_US);
  for (unsigned i = 0; i < PERF_HIST_BINS; i++) {
    n += (size_t)app_format(me->txbuf + n, sizeof me->txbuf - n, " %lu", (unsigned long)j->hist[i]);
  }
  n += (size_t)app_format(me->txbuf + n, sizeof me->txbuf - n, "\r\n");
  return n;
}
#endif

static size_t stats_line(Console *const me, unsigned part)
{
  uint32_t k = g_meas.cyc_per_us;
  if (part == 0u) {
    return fmt(me, "STATS,BEGIN\r\n");
  }
  if (part <= APP_ST_COUNT) {
    perf_stat_t s;
    meas_snapshot_stat((app_stat_t)(part - 1u), &s);
    return fmt(me, "STAT name=%s n=%lu min_us=%lu avg_us=%lu max_us=%lu\r\n", stat_names[part - 1u],
               (unsigned long)s.count, (unsigned long)(s.min / k), (unsigned long)(perf_avg(&s) / k),
               (unsigned long)(s.max / k));
  }
  switch (part - APP_ST_COUNT) {
    case 1: return jitter_line(me, "imu", &g_meas.jit[MEAS_JIT_IMU]);
    case 2: return jitter_line(me, "servo", &g_meas.jit[MEAS_JIT_SERVO]);
    case 3: return fmt(me, "LOAD pct=%u min=%u max=%u\r\n", g_meas.load_last, g_meas.load_min, g_meas.load_max);
    case 4:
      return fmt(me, "CNT rx_dropped=%lu imu_err=%lu btn=%lu\r\n", (unsigned long)me->hw->rx_dropped(),
                 (unsigned long)g_meas.imu_err, (unsigned long)g_meas.btn_events);
#if APP_LEAN
    case 5: return fmt(me, "STATS,END\r\n");
#else
    case 5: return hist_line(me); /* разом зі stats: вивід окремої команди сам додав би джитер */
    case 6: return fmt(me, "STATS,END\r\n");
#endif
    default: return 0;
  }
}

#if !APP_LEAN
static size_t perfcal_line(Console *const me, unsigned part)
{
  const app_hw_t *hw = me->hw;
  enum { N = 1000 };
  if (part == 0u) {
    uint32_t backward = 0;
    uint32_t prev = hw->cycles();
    uint32_t t0 = hw->cycles();
    for (int i = 0; i < N; i++) {
      uint32_t t = hw->cycles();
      backward += (int32_t)(t - prev) < 0;
      prev = t;
    }
    me->pc_read = (hw->cycles() - t0) / N;
    t0 = hw->cycles();
    for (int i = 0; i < N; i++) {
      hw->probe(APP_PROBE_REACT, true);
      hw->probe(APP_PROBE_REACT, false);
    }
    me->pc_probe = (hw->cycles() - t0) / N;
    me->pc_back = backward;
    me->pc_t0 = hw->cycles(); /* line40: від початку передачі рядка до TX_DONE */
    return fmt(me, "PERFCAL,line_of_40_bytes_xxxxxxxxxxxx\r\n");
  }
  if (part == 1u) {
    me->pc_t0 = (hw->cycles() - me->pc_t0) / g_meas.cyc_per_us;
    return fmt(me, "PERFCAL loop500_cyc=%lu\r\n", (unsigned long)hw->cal_loop());
  }
  if (part == 2u) {
    return fmt(me, "PERFCAL read_cyc=%lu probe_pair_cyc=%lu line40_us=%lu backward=%lu\r\n",
               (unsigned long)me->pc_read, (unsigned long)me->pc_probe, (unsigned long)me->pc_t0,
               (unsigned long)me->pc_back);
  }
  return 0;
}
#endif

#endif /* APP_MEAS */

static size_t report_line(Console *const me)
{
  unsigned part = me->part++;
  switch (me->rep) {
    case REP_HELP:
      return part < Q_DIM(help_lines) ? fmt(me, "%s", help_lines[part]) : 0u;
    case REP_OS: /* метрики FreeRTOS і QP — лише в bsp.c */
      return me->hw->os_report(me->os_id, part, me->txbuf, sizeof me->txbuf);
#if APP_MEAS
    case REP_STATS:
      return stats_line(me, part);
#if !APP_LEAN
    case REP_HIST:
      return part == 0u ? hist_line(me) : 0u;
    case REP_EVT: {
      uint32_t i = me->evt_first + part;
      if (i >= me->evt_end) {
        return 0;
      }
      const app_evt_t *ev = &g_meas.evt[i & (APP_EVT_LOG - 1u)];
      return fmt(me, "EVT t_us=%lu name=%s\r\n", (unsigned long)ev->t_us, evt_names[ev->id]);
    }
    case REP_PERFCAL:
      return perfcal_line(me, part);
#endif
#endif
#if APP_CAP
    case REP_CAPUART:
      if (part == 0u) {
        return fmt(me, "CAP,uart,BEGIN\r\n");
      }
      if (part == 1u) {
        me->hw->mark(true); /* MARK — на час передачі рядка, як app_print у ЛР2 */
        return fmt(me, "CAP,uart,payload=LR2-UART-0123456789\r\n");
      }
      me->hw->mark(false);
      aux_start(me, AUX_CAPUART, app_format(me->auxbuf, sizeof me->auxbuf, "CAP,uart,aux_payload=LR2-FT232RL-0123456789\r\n"));
      return 0;
#endif
    default:
      return 0;
  }
}

/** Почати передачу txbuf; Console не торкається буфера до TX_DONE. */
static QState send(Console *const me, size_t n)
{
  me->hw->con_tx_start(me->txbuf, n);
  return Q_TRAN(&Console_sending);
}

static QState report(Console *const me, rep_t r)
{
  me->rep = (uint8_t)r;
  me->part = 0;
  size_t n = report_line(me);
  if (n == 0u) {
    me->rep = REP_NONE;
    return Q_HANDLED();
  }
  return send(me, n);
}

/* ---- Команди ----------------------------------------------------------------------------- */
#if APP_SCN == SCN_FAULTS || APP_SCN == SCN_MUTEX
static QEvt const hogEvt = QEVT_INITIALIZER(HOG_SIG);
#endif
#if APP_SCN == SCN_FAULTS
static QEvt const scnEvt = QEVT_INITIALIZER(SCN_SIG);
#endif
#if APP_SCN == SCN_FAULTS || APP_SCN == SCN_MUTEX || APP_SCN == SCN_QFLOOD_NOMARG

/** Команди сценаріїв §9.2–9.3 (App/scenario.h). true — команду виконано, результат обробника в *r. */
static bool scn_command(Console *const me, const cli_cmd_t *c, QState *r)
{
  *r = Q_HANDLED();
  switch (c->id) {
#if APP_SCN != SCN_QFLOOD_NOMARG
    case CLI_FAULT_INV_MUTEX:
    case CLI_FAULT_INV_SEM: { /* інверсія, як ЛР4 §7.2.1: власник Traj займає ресурс, далі — подія INV від нього */
      me->inv_kind = c->id == CLI_FAULT_INV_MUTEX;
#if APP_SCN == SCN_FAULTS /* invmutex — власник вище за клієнта (§5.8, аналог успадкування); invsem — свій пріоритет */
      bsp_scn_prio(AO_Traj, me->inv_kind ? PRIO_CONTROLLER : PRIO_TRAJ);
#endif
      StampEvt *ev = Q_NEW(StampEvt, INV_SIG);
      ev->t = me->inv_kind;
      QACTIVE_POST(AO_Traj, &ev->super, &me->super);
      return true;
    }
#endif
#if APP_SCN == SCN_FAULTS
    case CLI_FAULT_STARVE:
      QACTIVE_POST(AO_Controller, &scnEvt, &me->super);
      return true;
#endif
#if APP_SCN != SCN_MUTEX
    case CLI_FAULT_QFLOOD: /* пачка подій з переривання — bsp.c */
      me->os_id = (uint8_t)c->id;
      *r = report(me, REP_OS);
      return true;
#endif
    default:
      return false;
  }
}
#endif

static QState execute(Console *const me, const cli_cmd_t *c, uint32_t t_eol, uint8_t stamped)
{
  const app_hw_t *hw = me->hw;
#if APP_SCN == SCN_FAULTS || APP_SCN == SCN_MUTEX || APP_SCN == SCN_QFLOOD_NOMARG
  QState r;
  if (scn_command(me, c, &r)) {
    return r;
  }
#endif
  switch (c->id) {
    case CLI_NONE:
      return Q_HANDLED();
    case CLI_HELP: return report(me, REP_HELP);
    case CLI_SELFTEST:
      selftest_begin(me, 0);
      return Q_HANDLED();
    case CLI_STATUS: { /* ланцюжок Controller -> Sensor -> Servo -> Traj -> Console */
      StatusEvt *s = Q_NEW(StatusEvt, STATUS_SIG);
      s->t_eol = t_eol;
      s->stamped = stamped;
      QACTIVE_POST(AO_Controller, &s->super, &me->super);
      return Q_HANDLED();
    }
#if APP_CAP
    case CLI_CAP_UART: return report(me, REP_CAPUART);
#else
    case CLI_CAP_I2C:
    case CLI_CAP_ANOMALY:
    case CLI_CAP_PWM:
    case CLI_CAP_SPI:
    case CLI_CAP_UART:
      ao_print(&me->super, "ERR,cap_not_in_this_build\r\n");
      return Q_HANDLED();
#endif
    case CLI_CAL:
    case CLI_RATE:
#if APP_CAP
    case CLI_CAP_I2C:
    case CLI_CAP_ANOMALY:
#endif
      ao_post_cmd(AO_Sensor, c, &me->super); /* власник I2C1 */
      return Q_HANDLED();
#if APP_CAP
    case CLI_CAP_PWM:
#endif
    case CLI_LIMITS:
    case CLI_SERVO:
      ao_post_cmd(AO_Servo, c, &me->super); /* власник TIM3 */
      return Q_HANDLED();
#if APP_CAP
    case CLI_CAP_SPI:
#endif
    case CLI_FAULT_POWERLOSS:
      ao_post_cmd(AO_Traj, c, &me->super); /* власник SPI1 і W25Q64 */
      return Q_HANDLED();
    case CLI_MODE_LIVE:
    case CLI_MODE_HOLD:
    case CLI_MODE_REC:
    case CLI_MODE_PLAY:
    case CLI_DUMP:
    case CLI_ERASE:
      ao_post_cmd(AO_Controller, c, &me->super); /* режими; dump і erase — лише в LIVE/HOLD */
      return Q_HANDLED();
#if APP_MEAS
    case CLI_TASKS:
    case CLI_STACK:
    case CLI_HEAP:
    case CLI_CTXSW:
    case CLI_QSTAT:
    case CLI_TRACE:
    case CLI_FAULT_INV_MUTEX:
    case CLI_FAULT_INV_SEM:
    case CLI_FAULT_STARVE:
    case CLI_FAULT_QFLOOD: /* метрики ОС і QP, сценарії — bsp.c */
      me->os_id = (uint8_t)c->id;
      return report(me, REP_OS);
    case CLI_STATS: return report(me, REP_STATS);
#if APP_LEAN
    case CLI_HIST:
    case CLI_EVT:
    case CLI_PERFCAL:
      ao_print(&me->super, "ERR,meas_not_in_this_build\r\n");
      return Q_HANDLED();
#else
    case CLI_HIST: return report(me, REP_HIST);
    case CLI_EVT:
      me->evt_end = g_meas.evt_n;
      me->evt_first = me->evt_end > APP_EVT_LOG ? me->evt_end - APP_EVT_LOG : 0u;
      return report(me, REP_EVT);
    case CLI_PERFCAL: return report(me, REP_PERFCAL);
#endif
#else
    case CLI_TASKS:
    case CLI_STACK:
    case CLI_HEAP:
    case CLI_CTXSW:
    case CLI_QSTAT:
    case CLI_TRACE:
    case CLI_FAULT_INV_MUTEX:
    case CLI_FAULT_INV_SEM:
    case CLI_FAULT_STARVE:
    case CLI_FAULT_QFLOOD:
    case CLI_STATS:
    case CLI_HIST:
    case CLI_EVT:
    case CLI_PERFCAL:
      ao_print(&me->super, "ERR,meas_not_in_this_build\r\n");
      return Q_HANDLED();
#endif
    case CLI_STATS_RESET:
      meas_reset(g_meas.jit[MEAS_JIT_IMU].period_us);
      ao_print(&me->super, "STATS,RESET\r\n");
      return Q_HANDLED();
    case CLI_MEM:
      ao_print(&me->super, "STACK used=%lu reserved=%lu\r\n", (unsigned long)hw->stack_used(),
               (unsigned long)hw->stack_size());
      return Q_HANDLED();
    case CLI_RESET:
      hw->reset();
      return Q_HANDLED();
    default:
      ao_print(&me->super, "ERR,unknown_command\r\n");
      return Q_HANDLED();
  }
}

/* ---- Стани ------------------------------------------------------------------------------- */
static QState Console_initial(Console *const me, void const *const par)
{
  Q_UNUSED_PAR(par);
  const app_hw_t *hw = me->hw;
  /* як app_init ЛР4: банер, самотест, далі (ланцюжком) TRAJ, MODE,LIVE і READY */
  ao_print(&me->super, "\r\nBOOT,fw=%s,git=%s,board=%s\r\n", hw->fw_version, hw->fw_git, hw->board_name);
  meas_evt(APP_EV_BOOT, hw->micros());
  selftest_begin(me, 1);
  return Q_TRAN(&Console_booting);
}

/* console: резервний канал і події, що не потребують буфера txbuf */
static QState Console_console(Console *const me, QEvt const *const e)
{
  switch (e->sig) {
    case AUX_DONE_SIG:
      aux_done(me);
      return Q_HANDLED();
#if APP_SCN == SCN_FAULTS || APP_SCN == SCN_MUTEX
    case INV_SIG: { /* Traj зайняв ресурс: запит клієнта Sensor, і Console (середній пріоритет) займає процесор */
      StampEvt *ev = Q_NEW(StampEvt, INV_SIG);
      ev->t = me->inv_kind;
      QACTIVE_POST(AO_Sensor, &ev->super, &me->super);
      me->hog = 0;
      me->hog_t0 = me->hw->micros();
      QACTIVE_POST(&me->super, &hogEvt, &me->super);
      return Q_HANDLED();
    }
    case HOG_SIG: { /* SCN_INV_MEDIUM_MS за годинником, як log у ЛР4, кроками ≤ 1 мс подіями собі: RTC-крок
                     * короткий, але процесор зайнятий. Старші AO (Sensor, Servo) витісняють кроки, як і в ЛР4 */
      uint32_t done = me->hw->micros() - me->hog_t0;
      if (done < SCN_INV_MEDIUM_MS * 1000u) {
        uint32_t left = SCN_INV_MEDIUM_MS * 1000u - done;
        bsp_scn_busy(left < 1000u ? left : 1000u);
        me->hog++;
        QACTIVE_POST(&me->super, &hogEvt, &me->super);
        return Q_HANDLED();
      }
#if APP_SCN == SCN_FAULTS
      bsp_scn_prio(AO_Traj, PRIO_TRAJ);
#endif
      ao_print(&me->super, "HOG,steps=%u,us=%lu\r\n", me->hog, (unsigned long)done);
      return Q_HANDLED();
    }
#endif
    default:
      break;
  }
  return Q_SUPER(&QHsm_top);
}

/* serving: txbuf вільний — подія може одразу стати передачею */
static QState Console_serving(Console *const me, QEvt const *const e)
{
  switch (e->sig) {
    case Q_ENTRY_SIG:
      (void)QActive_recall(&me->super, &me->deferQ); /* по одній: кожна відкладена подія — своя передача */
      return Q_HANDLED();
    case TEXT_SIG: {
      TextEvt const *t = Q_EVT_CAST(TextEvt);
      memcpy(me->txbuf, t->s, t->len);
      me->ack = t->ack;
      return send(me, t->len);
    }
    case STATUS_SIG: { /* кінець ланцюжка: усі поля зібрано */
      StatusEvt const *s = Q_EVT_CAST(StatusEvt);
      size_t n = fmt(me, "STATUS,mode=%s,t_ms=%lu,pitch_cdeg=%ld,roll_cdeg=%ld,pan_cdeg=%ld,tilt_cdeg=%ld,imu=%s,rec=%lu\r\n",
                     ao_mode_name(s->mode), (unsigned long)me->hw->time->millis(), (long)s->pitch_cdeg,
                     (long)s->roll_cdeg, (long)s->pan_cdeg, (long)s->tilt_cdeg, s->imu_lost ? "LOST" : "OK",
                     (unsigned long)s->rec);
      me->lat = s->stamped; /* час відповіді — до кінця передачі рядка, як блокувальний app_print ЛР4 */
      me->lat_t0 = s->t_eol;
      return send(me, n);
    }
    case ST_SIG: /* ланцюжок самотесту повернувся: FT232RL і SUMMARY */
      me->st = AO_CLONE(StEvt, e);
      aux_start(me, AUX_FT232, app_format(me->auxbuf, sizeof me->auxbuf, "FT232RL link check: %s %s\r\n",
                                          me->hw->board_name, me->hw->fw_version));
      return Q_HANDLED();
    default:
      break;
  }
  return Q_SUPER(&Console_console);
}

/* booting: команди чекають READY, як задача cli ЛР4, що стартувала після app_init */
static QState Console_booting(Console *const me, QEvt const *const e)
{
  switch (e->sig) {
    case LINE_SIG:
      if (!QActive_defer(&me->super, &me->deferQ, e)) {
        meas_inc(&g_meas.lost_lines);
      }
      return Q_HANDLED();
    case READY_SIG: /* Controller у LIVE: MODE,LIVE уже в черзі перед цією подією */
      me->booted = 1;
      meas_reset(APP_IMU_PERIOD_US);
      ao_print(&me->super, "READY\r\n");
      return Q_TRAN(&Console_running);
    default:
      break;
  }
  return Q_SUPER(&Console_serving);
}

static QState Console_running(Console *const me, QEvt const *const e)
{
  if (e->sig == LINE_SIG) {
    const app_hw_t *hw = me->hw;
    LineEvt const *l = Q_EVT_CAST(LineEvt);
    uint32_t t0 = hw->cycles();
    cli_cmd_t cmd = l->overflow ? (cli_cmd_t){ CLI_ERROR, 0, 0, 0 } : cli_parse(l->s);
    QState r = execute(me, &cmd, l->t_eol, (uint8_t)(l->stamped && cmd.id == CLI_STATUS));
    meas_add(APP_ST_CLI, hw->cycles() - t0);
    return r;
  }
  return Q_SUPER(&Console_serving);
}

/* sending: txbuf у драйвера. Нові події — у чергу відкладених до TX_DONE */
static QState Console_sending(Console *const me, QEvt const *const e)
{
  const app_hw_t *hw = me->hw;
  switch (e->sig) {
    case TX_DONE_SIG: {
      if (me->ack != NULL) { /* керування потоком dump: наступна порція */
        QACTIVE_POST(me->ack, &textAckEvt, &me->super);
        me->ack = NULL;
      }
      if (me->lat) {
        meas_add(APP_ST_CMD_LAT, hw->cycles() - me->lat_t0);
        me->lat = 0;
      }
      if (me->rep != REP_NONE) {
        size_t n = report_line(me);
        if (n != 0u) {
          hw->con_tx_start(me->txbuf, n);
          return Q_HANDLED();
        }
        me->rep = REP_NONE;
      }
      return me->booted ? Q_TRAN(&Console_running) : Q_TRAN(&Console_booting);
    }
    case TEXT_SIG:
    case LINE_SIG:
    case STATUS_SIG:
    case ST_SIG:
    case READY_SIG:
      if (!QActive_defer(&me->super, &me->deferQ, e)) {
        meas_inc(e->sig == LINE_SIG ? &g_meas.lost_lines : &g_meas.lost_defer);
      }
      return Q_HANDLED();
    default:
      break;
  }
  return Q_SUPER(&Console_console);
}
