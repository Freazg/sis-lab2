/**
 * @file    trajectory.c
 * @brief   AO Traj (пріоритет 2): задачі traj і long ЛР4 разом із м'ютексом FLASH — власник SPI1 і W25Q64.
 *          Запис траєкторії (FR-07) з подвійним буфером сторінок, відтворення (FR-08) із семплом наперед для
 *          Servo, довгі операції dump і erase (FR-09) по кроку на сторінку чи сектор, сканування при старті,
 *          самотест W25Q64 і cap spi. Обидві задачі ЛР4 працювали лише з флеш; з RTC-кроками окремий потік для
 *          довгої операції не потрібен (обґрунтування — docs/qp-design.md).
 *          Програмування і стирання не чекають BUSY у циклі: після команди Traj виходить з обробника, BUSY
 *          опитує часова подія POLL (TIMEOUT) щотіку, кінець операції — внутрішня подія FLASH_READY.
 *            traj ⊃ { idle, rec ⊃ { rec_starting, rec_on, rec_closing }, play,
 *                     op ⊃ { walking, erasing, aborting }, job }
 *          Діаграма — docs/statecharts/traj.puml.
 */
#include "ao.h"
#include "app_io.h"
#include "meas.h"
#include "selftest.h"
#include "traj.h"

#define SECTOR_MASK    (W25Q_SECTOR_SIZE - 1u)
#define TRAJ_END       (APP_TRAJ_BASE + APP_TRAJ_SECTORS * W25Q_SECTOR_SIZE)
#define TEAR_BYTES     100u      /* скільки байтів сторінки потрапляє у флеш перед «обривом живлення» */
#define CAP_FLASH_ADDR 0x7FF100u /* cap spi: сторінка в тестовому секторі ST_FLASH_TEST_ADDR */
#define CAP_FLASH_LEN  16u
#define DUMP_LINE_MAX  26u       /* "DUMP,31232,-32768,-32768\r\n" */
#ifndef TRAJ_OP_TIMEOUT_MS
#define TRAJ_OP_TIMEOUT_MS 120000u /* dump повної флеш (31 тис. рядків) при 115200 Бод — ≈ 45 с */
#endif

typedef enum { OP_NONE = 0, OP_PROG, OP_ERASE } flash_wait_t;
typedef enum { WALK_SCAN = 0, WALK_DUMP, WALK_ERASE } op_kind_t;
typedef enum { JOB_ST = 0, JOB_CAP } traj_job_t;

typedef struct {
  QActive super;
  QTimeEvt poll;  /* TIMEOUT: опитування BUSY; у walking — повтор, коли пул тексту вичерпано */
  QTimeEvt op_to; /* OP_TIMEOUT: межа часу довгої операції */
  const app_hw_t *hw;
  QEQueue deferQ;
  QEvtPtr deferSto[4];
  uint8_t page[2][TRAJ_PAGE_SIZE]; /* REC: одна заповнюється, друга програмується; решта — page[0] */
  uint8_t wbuf;
  traj_enc_t enc;
  traj_dec_t dec;
  uint32_t addr;       /* REC: сторінка, що заповнюється; PLAY, op: наступна */
  uint16_t session, seq;
  uint32_t samples;    /* REC, PLAY — для REC,DONE / PLAY,DONE і STATUS; op — рядки або семпли */
  uint32_t sent;       /* PLAY: семплів надіслано Servo (вони йдуть наперед) */
  uint32_t t_first, t_last;
  uint32_t pages;      /* op: сторінки або сектори */
  uint32_t lines;      /* op: семпли (scan) або рядки DUMP; STATUS rec лишається від REC/PLAY */
  uint8_t tear_next_page;
  uint8_t end_sent;    /* PLAY: TRAJ_END уже надіслано */
  uint8_t full;        /* REC: флеш заповнена або помилка — семпли до TRAJ_STOP ігноруються */
  uint8_t kind;        /* op_kind_t */
  uint8_t wait_op;     /* flash_wait_t: що зараз виконує флеш */
  uint8_t last_op;     /* що щойно закінчилось (для FLASH_READY) */
  uint32_t wait_t0;
  uint8_t job, step;
  StEvt *st;
  dev_status_t job_st;
  uint32_t t_erase;
  uint8_t pattern[ST_FLASH_TEST_LEN];
#if APP_SCN == SCN_FAULTS || APP_SCN == SCN_MUTEX
  QTimeEvt inv_te; /* INV_DONE: кінець утримання ресурсу в сценарії інверсії */
  uint8_t inv_kind, inv_held, inv_pending;
#endif
} Traj;

static Traj l_traj;
QActive *const AO_Traj = &l_traj.super;

static QState Traj_initial(Traj *const me, void const *const par);
static QState Traj_traj(Traj *const me, QEvt const *const e);
static QState Traj_idle(Traj *const me, QEvt const *const e);
static QState Traj_rec(Traj *const me, QEvt const *const e);
static QState Traj_rec_starting(Traj *const me, QEvt const *const e);
static QState Traj_rec_on(Traj *const me, QEvt const *const e);
static QState Traj_rec_closing(Traj *const me, QEvt const *const e);
static QState Traj_play(Traj *const me, QEvt const *const e);
static QState Traj_op(Traj *const me, QEvt const *const e);
static QState Traj_walking(Traj *const me, QEvt const *const e);
static QState Traj_erasing(Traj *const me, QEvt const *const e);
static QState Traj_aborting(Traj *const me, QEvt const *const e);
static QState Traj_job(Traj *const me, QEvt const *const e);

/* внутрішні: кінець операції флеш і межа часу довгої операції (Traj собі) */
enum { FLASH_READY_SIG = MAX_SIG, OP_TIMEOUT_SIG };
static QEvt const flashReadyEvt = QEVT_INITIALIZER(FLASH_READY_SIG);
static QEvt const readyEvt = QEVT_INITIALIZER(READY_SIG);
static QEvt const trajEndEvt = QEVT_INITIALIZER(TRAJ_END_SIG);
#if APP_SCN == SCN_FAULTS || APP_SCN == SCN_MUTEX
static QEvt const invEvt = QEVT_INITIALIZER(INV_SIG);
#endif
#if APP_SCN == SCN_FAULTS
static QEvt const invDoneEvt = QEVT_INITIALIZER(INV_DONE_SIG);
#endif

void Traj_ctor(const app_hw_t *hw)
{
  Traj *const me = &l_traj;
  QActive_ctor(&me->super, Q_STATE_CAST(&Traj_initial));
  QTimeEvt_ctorX(&me->poll, &me->super, TIMEOUT_SIG, 0U);
  QTimeEvt_ctorX(&me->op_to, &me->super, OP_TIMEOUT_SIG, 0U);
#if APP_SCN == SCN_FAULTS || APP_SCN == SCN_MUTEX
  QTimeEvt_ctorX(&me->inv_te, &me->super, INV_DONE_SIG, 0U);
#endif
  QEQueue_init(&me->deferQ, me->deferSto, Q_DIM(me->deferSto));
  meas_defer_register("Traj", &me->deferQ);
  me->hw = hw;
}

static QState Traj_initial(Traj *const me, void const *const par)
{
  Q_UNUSED_PAR(par);
  Q_UNUSED_PAR(me);
  return Q_TRAN(&Traj_idle);
}

/* ---- Операції флеш: одна транзакція SPI за крок, BUSY — опитуванням ----------------------- */
static dev_status_t read_page(Traj *const me, uint32_t addr)
{
  const app_hw_t *hw = me->hw;
  hw->probe(APP_PROBE_LONG, true);
  uint32_t t0 = hw->cycles();
  dev_status_t st = w25q64_read(hw->flash, addr, me->page[0], TRAJ_PAGE_SIZE);
  meas_add(APP_ST_READ, hw->cycles() - t0);
  hw->probe(APP_PROBE_LONG, false);
  return st;
}

/** BUSY знято (або вичерпано час): вимірювання і FLASH_READY собі першим у черзі. */
static void flash_done(Traj *const me)
{
  const app_hw_t *hw = me->hw;
  bool prog = me->wait_op == OP_PROG;
  meas_add(prog ? APP_ST_PROG : APP_ST_ERASE, hw->cycles() - me->wait_t0);
  meas_evt(prog ? APP_EV_PROG_DONE : APP_EV_ERASE_DONE, hw->micros());
  hw->probe(APP_PROBE_LONG, false);
  me->last_op = me->wait_op;
  me->wait_op = OP_NONE;
#if APP_SCN == SCN_MUTEX
  bsp_scn_give(SCN_RES_BUS);
#endif
  QACTIVE_POST_LIFO(&me->super, &flashReadyEvt);
}

/** Почати програмування (data != NULL) або стирання; FLASH_READY прийде, коли BUSY зніметься. */
static dev_status_t flash_start(Traj *const me, uint32_t addr, const uint8_t *data, size_t len)
{
  const app_hw_t *hw = me->hw;
  flash_wait_t op = data != NULL ? OP_PROG : OP_ERASE;
#if APP_SCN == SCN_MUTEX /* §9.3.1: «шина» зайнята до кінця запису у флеш, як м'ютекс у ЛР4 */
  (void)bsp_scn_take(SCN_RES_BUS, UINT32_MAX);
#endif
  hw->probe(APP_PROBE_LONG, true);
  meas_evt(op == OP_PROG ? APP_EV_PROG_START : APP_EV_ERASE_START, hw->micros());
  me->wait_t0 = hw->cycles();
  dev_status_t st = op == OP_PROG ? w25q64_page_program_start(hw->flash, addr, data, len)
                                  : w25q64_sector_erase_start(hw->flash, addr);
  if (st != DEV_OK) {
    hw->probe(APP_PROBE_LONG, false);
#if APP_SCN == SCN_MUTEX
    bsp_scn_give(SCN_RES_BUS);
#endif
    return st;
  }
  me->wait_op = (uint8_t)op;
#if APP_SCN == SCN_BLOCK_FLASH /* §9.3.2: очікування BUSY в обробнику, а не подією POLL — порушення §4.1 п. 2 */
  bool busy = true;
  while (w25q64_busy(hw->flash, &busy) == DEV_OK && busy) {
    bsp_scn_delay(1u);
  }
  flash_done(me);
#else
  QTimeEvt_armX(&me->poll, 1U, 0U);
#endif
  return DEV_OK;
}

/** Сторінка траєкторії addr у page[0] того самого сеансу і з очікуваним номером seq (seq == 0 — сеанс з неї). */
static bool load_page(Traj *const me, uint32_t addr, uint32_t seq)
{
  uint8_t *p = me->page[0];
  if (addr >= TRAJ_END || read_page(me, addr) != DEV_OK || !traj_page_valid(p)) {
    return false;
  }
  if (seq == 0u) {
    me->session = traj_page_session(p);
  }
  return traj_page_session(p) == me->session && traj_page_seq(p) == seq;
}

static void reply_ready(Traj *const me, app_mode_t m, bool ok)
{
  Q_UNUSED_PAR(me); /* відправник потрібен лише QS */
  ModeEvt *r = Q_NEW(ModeEvt, TRAJ_READY_SIG);
  r->mode = (uint8_t)m;
  r->ok = ok;
  QACTIVE_POST(AO_Controller, &r->super, &me->super);
}

/** Усі відкладені — на початок черги. Те, що в новому стані знову не можна обробити, відкладеться знову;
 *  по одній recall не вистачило б: старіший запит (самотест) заступив би TRAJ_STOP. */
static void recall_all(Traj *const me)
{
  while (QActive_recall(&me->super, &me->deferQ)) {
  }
}

static QState defer(Traj *const me, QEvt const *const e)
{
  if (!QActive_defer(&me->super, &me->deferQ, e)) {
    meas_inc(&g_meas.lost_defer);
  }
  return Q_HANDLED();
}

/* ---- Самотест W25Q64 і cap spi: кроки між опитуваннями BUSY --------------------------------- */
/** Крок самотесту; true — закінчено. Стадії як у check_flash ЛР2: jedec, erase, blank, program, readback. */
static bool st_flash_step(Traj *const me)
{
  static const char *const stage[] = { "jedec", "erase", "blank", "program", "readback" };
  const app_hw_t *hw = me->hw;
  w25q64_t *f = hw->flash;
  uint8_t rd[ST_FLASH_TEST_LEN];
  uint32_t mismatch = 0;
  unsigned s = 0;
  if (me->step == 0u) {
    me->t_erase = 0;
    me->job_st = w25q64_probe(f, hw->spi, hw->time);
    if (me->job_st == DEV_OK) {
      s = 1;
      me->t_erase = hw->time->millis();
      me->job_st = flash_start(me, ST_FLASH_TEST_ADDR, NULL, 0);
    }
  } else {
    me->job_st = w25q64_read(f, ST_FLASH_TEST_ADDR, rd, sizeof rd);
    for (uint32_t i = 0; i < sizeof rd; i++) {
      mismatch += rd[i] != (me->step == 1u ? 0xFFu : me->pattern[i]);
    }
    if (me->job_st == DEV_OK && mismatch != 0u) {
      me->job_st = DEV_ERR_VERIFY;
    }
    s = me->step == 1u ? 2u : 4u;
    if (me->step == 1u) {
      me->t_erase = hw->time->millis() - me->t_erase;
      mismatch = 0; /* у ЛР2 mismatch рахувався лише на readback */
      if (me->job_st == DEV_OK) {
        s = 3;
        selftest_flash_pattern(me->pattern, sizeof me->pattern, (uint8_t)hw->time->millis());
        me->job_st = flash_start(me, ST_FLASH_TEST_ADDR, me->pattern, sizeof me->pattern);
      }
    }
  }
  me->step++;
  if (me->job_st == DEV_OK && s != 4u) {
    return false; /* чекаємо FLASH_READY */
  }
  st_verdict(&me->super, me->st, "W25Q64", me->job_st == DEV_OK,
             "bus=SPI1,jedec=%02X%02X%02X,test_addr=0x%06lX,len=%u,erase_ms=%lu,mismatch=%lu,stage=%s,err=%s\r\n",
             f->jedec[0], f->jedec[1], f->jedec[2], (unsigned long)ST_FLASH_TEST_ADDR, (unsigned)ST_FLASH_TEST_LEN,
             (unsigned long)me->t_erase, (unsigned long)mismatch, stage[s], dev_status_str(me->job_st));
  QACTIVE_POST(AO_Servo, &me->st->super, &me->super); /* далі сервоприводи */
  me->st = NULL;
  return true;
}

#if APP_CAP
/** cap spi: JEDEC -> програмування 16 Б (WREN, 02h, опитування BUSY) -> читання. */
static bool cap_spi_step(Traj *const me)
{
  const app_hw_t *hw = me->hw;
  if (me->step++ == 0u) {
    uint8_t id[3] = { 0 };
    hw->mark(true);
    dev_status_t st = w25q64_read_jedec(hw->flash, id);
    hw->mark(false);
    ao_print(&me->super, "CAP,spi,jedec=%02X%02X%02X,st=%s\r\n", id[0], id[1], id[2], dev_status_str(st));
    selftest_flash_pattern(me->pattern, CAP_FLASH_LEN, 0xA5);
    hw->mark(true); /* спад MARK — після кінця BUSY, як w25q64_page_program у ЛР2 */
    me->job_st = flash_start(me, CAP_FLASH_ADDR, me->pattern, CAP_FLASH_LEN);
    if (me->job_st == DEV_OK) {
      return false;
    }
  }
  hw->mark(false);
  ao_print(&me->super, "CAP,spi,program_addr=0x%06lX,len=%u,st=%s\r\n", (unsigned long)CAP_FLASH_ADDR,
           (unsigned)CAP_FLASH_LEN, dev_status_str(me->job_st));
  uint8_t *rd = me->page[0];
  hw->mark(true);
  dev_status_t st = w25q64_read(hw->flash, CAP_FLASH_ADDR, rd, CAP_FLASH_LEN);
  hw->mark(false);
  char hex[2u * CAP_FLASH_LEN + 1u];
  for (unsigned i = 0; i < CAP_FLASH_LEN; i++) {
    app_format(hex + 2u * i, 3u, "%02X", rd[i]);
  }
  ao_print(&me->super, "CAP,spi,read=%s,st=%s\r\nCAP,spi,END\r\n", hex, dev_status_str(st));
  return true;
}
#endif /* APP_CAP */

/* ---- Стани ----------------------------------------------------------------------------- */
/* traj: опитування BUSY і запити, що не залежать від сеансу */
static QState Traj_traj(Traj *const me, QEvt const *const e)
{
  const app_hw_t *hw = me->hw;
  switch (e->sig) {
    case TIMEOUT_SIG: { /* POLL: BUSY знято? */
      bool busy = false;
      dev_status_t st = w25q64_busy(hw->flash, &busy);
      if (st == DEV_OK && busy && hw->cycles() - me->wait_t0 < W25Q_T_SE_MAX_MS * 1000u * g_meas.cyc_per_us) {
        QTimeEvt_armX(&me->poll, 1U, 0U);
        return Q_HANDLED();
      }
      flash_done(me);
      return Q_HANDLED();
    }
#if APP_SCN == SCN_FAULTS || APP_SCN == SCN_MUTEX
    case INV_SIG: /* інверсія: зайняти ресурс на SCN_INV_HOLD_MS (утримання — часом, процесор вільний) */
      me->inv_kind = (uint8_t)Q_EVT_CAST(StampEvt)->t;
#if APP_SCN == SCN_MUTEX
      (void)bsp_scn_take(me->inv_kind ? SCN_RES_MUTEX : SCN_RES_SEM, UINT32_MAX);
#else
      me->inv_held = 1;
#endif
      QTimeEvt_armX(&me->inv_te, ao_ms(SCN_INV_HOLD_MS), 0U);
      QACTIVE_POST(AO_Console, &invEvt, &me->super);
      return Q_HANDLED();
    case INV_DONE_SIG: /* утримання скінчилось */
#if APP_SCN == SCN_MUTEX
      bsp_scn_give(me->inv_kind ? SCN_RES_MUTEX : SCN_RES_SEM);
#else
      me->inv_held = 0;
      if (me->inv_pending) {
        me->inv_pending = 0;
        QACTIVE_POST(AO_Sensor, &invDoneEvt, &me->super);
      }
#endif
      return Q_HANDLED();
#endif
#if APP_SCN == SCN_FAULTS
    case INV_REQ_SIG: /* запит клієнта: ресурс зайнятий — відповідь після утримання */
      if (me->inv_held) {
        me->inv_pending = 1;
      } else {
        QACTIVE_POST(AO_Sensor, &invDoneEvt, &me->super);
      }
      return Q_HANDLED();
#endif
    case STATUS_SIG: { /* останнє поле STATUS — rec; рядок друкує Console */
      StatusEvt *s = AO_CLONE(StatusEvt, e);
      s->rec = me->samples;
      QACTIVE_POST(AO_Console, &s->super, &me->super);
      return Q_HANDLED();
    }
    case CMD_SIG: {
      cli_cmd_id_t id = Q_EVT_CAST(CmdEvt)->cmd.id;
      if (id == CLI_FAULT_POWERLOSS) {
        me->tear_next_page = 1;
        ao_print(&me->super, "FAULT,powerloss_armed\r\n");
        return Q_HANDLED();
      }
      if (id == CLI_DUMP || id == CLI_ERASE) {
        ao_print(&me->super, "ERR,busy\r\n"); /* друга довга операція, як long_busy ЛР4 */
        return Q_HANDLED();
      }
      return defer(me, e); /* cap spi — лише в idle */
    }
    case ST_SIG:
    case REC_START_SIG:
    case PLAY_START_SIG:
      return defer(me, e); /* флеш зайнята: виконати, коли Traj повернеться в idle */
    default: /* запізнілі TEXT_ACK, OP_TIMEOUT, семпли після виходу з REC чи PLAY, TRAJ_STOP — відкидаються */
      if (e->sig >= Q_USER_SIG) {
        return Q_HANDLED();
      }
      break;
  }
  return Q_SUPER(&QHsm_top);
}

static QState Traj_idle(Traj *const me, QEvt const *const e)
{
  const app_hw_t *hw = me->hw;
  switch (e->sig) {
    case Q_ENTRY_SIG:
      recall_all(me);
      return Q_HANDLED();
    case SCAN_SIG:
      me->kind = WALK_SCAN;
      return Q_TRAN(&Traj_walking);
    case REC_START_SIG: /* як app_rec_begin ЛР4: номер сеансу, стирання першого сектора */
      me->session = 0;
      (void)load_page(me, APP_TRAJ_BASE, 0);
      me->session++;
      if (flash_start(me, APP_TRAJ_BASE, NULL, 0) != DEV_OK) {
        ao_print(&me->super, "ERR,flash_erase\r\n");
        reply_ready(me, APP_MODE_REC, false);
        return Q_HANDLED();
      }
      return Q_TRAN(&Traj_rec_starting);
    case PLAY_START_SIG: /* як app_play_begin ЛР4 */
      me->samples = 0;
      me->sent = 0;
      me->end_sent = 0;
      if (!load_page(me, APP_TRAJ_BASE, 0)) {
        ao_print(&me->super, "ERR,no_trajectory\r\n");
        reply_ready(me, APP_MODE_PLAY, false);
        return Q_HANDLED();
      }
      traj_dec_begin(&me->dec, me->page[0]);
      me->addr = APP_TRAJ_BASE + TRAJ_PAGE_SIZE;
      me->seq = 1;
      me->t_first = hw->micros();
      me->t_last = me->t_first;
      reply_ready(me, APP_MODE_PLAY, true);
      return Q_TRAN(&Traj_play);
    case ST_SIG:
      me->st = AO_CLONE(StEvt, e);
      me->job = JOB_ST;
      return Q_TRAN(&Traj_job);
    case CMD_SIG:
      switch (Q_EVT_CAST(CmdEvt)->cmd.id) {
#if APP_CAP
        case CLI_CAP_SPI:
          ao_print(&me->super, "CAP,spi,BEGIN\r\n");
          me->job = JOB_CAP;
          return Q_TRAN(&Traj_job);
#endif
        case CLI_DUMP:
          me->kind = WALK_DUMP;
          return Q_TRAN(&Traj_walking);
        case CLI_ERASE:
          me->kind = WALK_ERASE;
          return Q_TRAN(&Traj_erasing);
        default:
          break;
      }
      break;
    default:
      break;
  }
  return Q_SUPER(&Traj_traj);
}

/* rec: семпли Servo (FR-07) — у поточну сторінку; повна сторінка програмується без очікування, наступні
 * семпли пишуться в другий буфер. Сторінка — 122 семпли (2,4 с), тож обидва буфери зайняті не бувають */
static QState Traj_rec(Traj *const me, QEvt const *const e)
{
  const app_hw_t *hw = me->hw;
  switch (e->sig) {
    case REC_SAMPLE_SIG: {
      uint32_t t0 = hw->cycles();
      traj_sample_t s = { Q_EVT_CAST(SampleEvt)->pan, Q_EVT_CAST(SampleEvt)->tilt };
      if (me->full) {
        return Q_HANDLED();
      }
      if (!traj_enc_add(&me->enc, s)) { /* сторінка повна: програмування, нова сторінка в другому буфері */
        traj_enc_finish(&me->enc);
        if (me->wait_op != OP_NONE
            || flash_start(me, me->addr, me->page[me->wbuf], me->tear_next_page ? TEAR_BYTES : TRAJ_PAGE_SIZE)
                   != DEV_OK) {
          ao_print(&me->super, "ERR,flash_program\r\n");
          me->full = 1;
          QACTIVE_POST(AO_Controller, &trajEndEvt, &me->super);
          return Q_HANDLED();
        }
        me->addr += TRAJ_PAGE_SIZE;
        me->seq++;
        me->wbuf ^= 1u;
        traj_enc_begin(&me->enc, me->page[me->wbuf], me->session, me->seq);
        (void)traj_enc_add(&me->enc, s);
      }
      me->samples++;
      me->t_last = hw->micros();
      meas_add(APP_ST_REC, hw->cycles() - t0);
      return Q_HANDLED();
    }
    case TRAJ_STOP_SIG:
      if (me->wait_op != OP_NONE) {
        return defer(me, e); /* сторінка ще програмується */
      }
      break;
    case FLASH_READY_SIG:
      if (me->tear_next_page) { /* сценарій 6.2: «обрив живлення» посеред сторінки */
        me->tear_next_page = 0;
        hw->reset(); /* на платі сюди керування не повертається */
      }
      recall_all(me); /* TRAJ_STOP, що чекав кінця програмування */
      break;
    case Q_EXIT_SIG:
      ao_print(&me->super, "REC,DONE,session=%u,samples=%lu,pages=%u,dur_us=%lu\r\n", me->session,
               (unsigned long)me->samples, me->seq, (unsigned long)(me->t_last - me->t_first));
      return Q_HANDLED();
    default:
      break;
  }
  return Q_SUPER(&Traj_traj);
}

/* rec_starting: стирання першого сектора; Controller чекає TRAJ_READY */
static QState Traj_rec_starting(Traj *const me, QEvt const *const e)
{
  if (e->sig == FLASH_READY_SIG) {
    me->seq = 0;
    me->addr = APP_TRAJ_BASE;
    me->samples = 0;
    me->wbuf = 0;
    me->full = 0;
    me->t_first = me->hw->micros();
    me->t_last = me->t_first;
    traj_enc_begin(&me->enc, me->page[0], me->session, 0);
    reply_ready(me, APP_MODE_REC, true);
    return Q_TRAN(&Traj_rec_on);
  }
  return Q_SUPER(&Traj_rec);
}

/* rec_on: запис іде; на межі сектора після програмування стирається наступний, як rec_flush ЛР4 */
static QState Traj_rec_on(Traj *const me, QEvt const *const e)
{
  switch (e->sig) {
    case FLASH_READY_SIG:
      if (me->last_op == OP_PROG && (me->addr & SECTOR_MASK) == 0u && !me->full) {
        if (me->addr >= TRAJ_END || flash_start(me, me->addr, NULL, 0) != DEV_OK) { /* флеш заповнена: HOLD */
          me->full = 1;
          me->enc.n = 0;
          QACTIVE_POST(AO_Controller, &trajEndEvt, &me->super);
        }
      }
      break;
    case TRAJ_STOP_SIG: /* як app_rec_end ЛР4: дописати неповну сторінку */
      if (me->wait_op != OP_NONE) {
        break; /* відкладає rec */
      }
      if (!me->full && me->enc.n != 0u) {
        traj_enc_finish(&me->enc);
        if (flash_start(me, me->addr, me->page[me->wbuf], me->tear_next_page ? TEAR_BYTES : TRAJ_PAGE_SIZE)
            == DEV_OK) {
          me->seq++;
          return Q_TRAN(&Traj_rec_closing);
        }
      }
      return Q_TRAN(&Traj_idle);
    default:
      break;
  }
  return Q_SUPER(&Traj_rec);
}

/* rec_closing: остання сторінка програмується; REC,DONE — після неї */
static QState Traj_rec_closing(Traj *const me, QEvt const *const e)
{
  if (e->sig == FLASH_READY_SIG) {
    (void)Traj_rec(me, e); /* обрив живлення, якщо заплановано */
    return Q_TRAN(&Traj_idle);
  }
  return Q_SUPER(&Traj_rec);
}

/* play: на кожен PLAY_NEXT — наступний семпл для Servo; нова сторінка читається тут же (одна транзакція) */
static QState Traj_play(Traj *const me, QEvt const *const e)
{
  switch (e->sig) {
    case PLAY_NEXT_SIG: {
      uint32_t t = Q_EVT_CAST(StampEvt)->t;
      if (t != 0u) { /* Servo застосував попередній семпл */
        me->samples++;
        me->t_last = t;
      }
      traj_sample_t s;
      while (!traj_dec_next(&me->dec, &s)) {
        if (!load_page(me, me->addr, me->seq)) {
          if (!me->end_sent && me->samples == me->sent) { /* Servo застосував останній: Controller -> HOLD */
            me->end_sent = 1;
            QACTIVE_POST(AO_Controller, &trajEndEvt, &me->super);
          }
          return Q_HANDLED();
        }
        traj_dec_begin(&me->dec, me->page[0]);
        me->addr += TRAJ_PAGE_SIZE;
        me->seq++;
      }
      me->sent++;
      SampleEvt *n = Q_NEW(SampleEvt, PLAY_SAMPLE_SIG);
      n->pan = s.pan;
      n->tilt = s.tilt;
      QACTIVE_POST(AO_Servo, &n->super, &me->super);
      return Q_HANDLED();
    }
    case TRAJ_STOP_SIG:
      ao_print(&me->super, "PLAY,DONE,session=%u,samples=%lu,dur_us=%lu\r\n", me->session,
               (unsigned long)me->samples, (unsigned long)(me->t_last - me->t_first));
      return Q_TRAN(&Traj_idle);
    default:
      break;
  }
  return Q_SUPER(&Traj_traj);
}

/* op: довга операція (задача long ЛР4) і сканування при старті. REC, PLAY і самотест чекають її кінця, як у
 * ЛР4. OP_TIMEOUT — межа часу: операцію скасовано, а відповідь, що прийде пізніше (TEXT_ACK, FLASH_READY),
 * у idle відкидається */
static QState Traj_op(Traj *const me, QEvt const *const e)
{
  static const char *const op_name[] = { "scan", "dump", "erase" };
  switch (e->sig) {
    case Q_ENTRY_SIG:
      me->addr = APP_TRAJ_BASE;
      me->pages = 0;
      me->lines = 0;
      QTimeEvt_armX(&me->op_to, ao_ms(TRAJ_OP_TIMEOUT_MS), 0U);
      return Q_HANDLED();
    case Q_EXIT_SIG:
      (void)QTimeEvt_disarm(&me->op_to);
      return Q_HANDLED();
    case OP_TIMEOUT_SIG:
      ao_print(&me->super, "ERR,timeout,op=%s\r\n", op_name[me->kind]);
      return me->wait_op != OP_NONE ? Q_TRAN(&Traj_aborting) : Q_TRAN(&Traj_idle);
    default:
      break;
  }
  return Q_SUPER(&Traj_traj);
}

/** dump: порція рядків поточної сторінки в один TextEvt з підтвердженням; false — сторінку вичерпано. */
static bool dump_chunk(Traj *const me)
{
  TextEvt *t = Q_NEW_X(TextEvt, 2U, TEXT_SIG); /* запас: Sensor і Controller не мають лишитись без тексту */
  if (t == NULL) {
    QTimeEvt_armX(&me->poll, 1U, 0U); /* повтор через тік */
    return true;
  }
  size_t n = 0;
  traj_sample_t s;
  while (n + DUMP_LINE_MAX < sizeof t->s && traj_dec_next(&me->dec, &s)) {
    n += (size_t)app_format(t->s + n, sizeof t->s - n, "DUMP,%lu,%d,%d\r\n", (unsigned long)me->lines, s.pan,
                            s.tilt);
    me->lines++;
  }
  if (n == 0u) {
    QF_gc(&t->super); /* подію не надіслано: повернути блок у пул */
    return false;
  }
  t->len = (uint8_t)n;
  t->ack = &me->super;
  QACTIVE_POST(AO_Console, &t->super, &me->super);
  return true;
}

/** Наступна сторінка: як app_traj_scan і app_traj_dump ЛР4 — поки сеанс і номер сторінки збігаються. */
static QState walk_page(Traj *const me)
{
  for (;;) {
    if (!load_page(me, me->addr, me->pages)) {
      if (me->kind == WALK_DUMP) {
        meas_evt(APP_EV_DUMP_DONE, me->hw->micros());
        ao_print(&me->super, "DUMP,END,session=%u,samples=%lu,pages=%lu,crc=OK\r\n", me->session,
                 (unsigned long)me->lines, (unsigned long)me->pages);
      } else { /* стерта сторінка — це кінець, а не пошкодження */
        uint8_t torn = (uint8_t)(me->addr < TRAJ_END && !traj_page_valid(me->page[0]) && me->page[0][0] != 0xFFu);
        ao_print(&me->super, "TRAJ,session=%u,pages=%lu,samples=%lu,torn=%u\r\n", me->pages ? me->session : 0u,
                 (unsigned long)me->pages, (unsigned long)me->lines, torn);
        QACTIVE_POST(AO_Controller, &readyEvt, &me->super); /* MODE,LIVE і READY — після рядка TRAJ */
      }
      return Q_TRAN(&Traj_idle);
    }
    me->pages++;
    me->addr += TRAJ_PAGE_SIZE;
    if (me->kind == WALK_SCAN) { /* лише лічба; наступна сторінка — наступним кроком */
      me->lines += traj_page_samples(me->page[0]);
      QACTIVE_POST(&me->super, &flashReadyEvt, &me->super);
      return Q_HANDLED();
    }
    traj_dec_begin(&me->dec, me->page[0]);
    if (dump_chunk(me)) {
      return Q_HANDLED();
    }
  }
}

/* walking: сканування при старті (сторінка за крок) або dump (рядки порціями — наступна після TEXT_ACK) */
static QState Traj_walking(Traj *const me, QEvt const *const e)
{
  switch (e->sig) {
    case Q_ENTRY_SIG:
      if (me->kind == WALK_DUMP) {
        meas_evt(APP_EV_DUMP_START, me->hw->micros());
      }
      QACTIVE_POST_LIFO(&me->super, &flashReadyEvt); /* перша сторінка — окремим кроком */
      return Q_HANDLED();
    case FLASH_READY_SIG:
      return walk_page(me);
    case TEXT_ACK_SIG: /* порцію передано */
    case TIMEOUT_SIG:  /* повтор після вичерпаного пулу */
      return dump_chunk(me) ? Q_HANDLED() : walk_page(me);
    default:
      break;
  }
  return Q_SUPER(&Traj_op);
}

/* erasing: як app_traj_erase ЛР4 — 16 секторів, кожен окремим стиранням з опитуванням BUSY */
#if APP_SCN == SCN_LONG_STEP
/* §9.3.3: уся операція одним RTC-кроком — 16 стирань, BUSY активним опитуванням (без блокування) */
static QState Traj_erasing(Traj *const me, QEvt const *const e)
{
  const app_hw_t *hw = me->hw;
  switch (e->sig) {
    case Q_ENTRY_SIG:
      QACTIVE_POST_LIFO(&me->super, &flashReadyEvt); /* з entry перехід неможливий */
      return Q_HANDLED();
    case FLASH_READY_SIG:
      hw->probe(APP_PROBE_LONG, true);
      for (; me->addr < TRAJ_END; me->addr += W25Q_SECTOR_SIZE) {
        bool busy = true;
        if (w25q64_sector_erase_start(hw->flash, me->addr) == DEV_OK) {
          while (w25q64_busy(hw->flash, &busy) == DEV_OK && busy) {
          }
          me->pages++;
        }
      }
      hw->probe(APP_PROBE_LONG, false);
      ao_print(&me->super, "ERASE,DONE,sectors=%lu\r\n", (unsigned long)me->pages);
      return Q_TRAN(&Traj_idle);
    default:
      break;
  }
  return Q_SUPER(&Traj_op);
}
#else
static QState Traj_erasing(Traj *const me, QEvt const *const e)
{
  switch (e->sig) {
    case FLASH_READY_SIG:
      me->pages += me->last_op == OP_ERASE; /* сектор стерто (а не пропущено через помилку команди) */
      me->addr += W25Q_SECTOR_SIZE;
      if (me->addr >= TRAJ_END) {
        ao_print(&me->super, "ERASE,DONE,sectors=%lu\r\n", (unsigned long)me->pages);
        return Q_TRAN(&Traj_idle);
      }
      /* fall through */
    case Q_ENTRY_SIG:
      me->last_op = OP_NONE;
      if (flash_start(me, me->addr, NULL, 0) != DEV_OK) {
        QACTIVE_POST_LIFO(&me->super, &flashReadyEvt);
      }
      return Q_HANDLED();
    default:
      break;
  }
  return Q_SUPER(&Traj_op);
}

#endif

/* aborting: таймаут прийшов під час стирання — дочекатися BUSY, щоб idle не почав нову операцію на зайнятій флеш */
static QState Traj_aborting(Traj *const me, QEvt const *const e)
{
  if (e->sig == FLASH_READY_SIG) {
    return Q_TRAN(&Traj_idle);
  }
  return Q_SUPER(&Traj_traj);
}

/* job: самотест W25Q64 або cap spi; кроки — між опитуваннями BUSY. Перший крок — подією собі, бо з entry
 * перехід неможливий, а крок може одразу закінчити роботу */
static QState Traj_job(Traj *const me, QEvt const *const e)
{
  switch (e->sig) {
    case Q_ENTRY_SIG:
      me->step = 0;
      QACTIVE_POST_LIFO(&me->super, &flashReadyEvt);
      return Q_HANDLED();
    case FLASH_READY_SIG:
#if APP_CAP
      if (me->job == JOB_CAP ? cap_spi_step(me) : st_flash_step(me)) {
#else
      if (st_flash_step(me)) {
#endif
        return Q_TRAN(&Traj_idle);
      }
      return Q_HANDLED();
    default:
      break;
  }
  return Q_SUPER(&Traj_traj);
}
