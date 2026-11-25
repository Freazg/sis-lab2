#include "ao_host.h"

#include <setjmp.h>
#include <string.h>

#include "fake_time.h"
#include "meas.h"

fake_hw_t g_fake;
void (*host_before_start)(fake_hw_t *f);
extern jmp_buf *host_err_jmp;

static QF_MPOOL_EL(StatusEvt) smallSto[20];
static QF_MPOOL_EL(TextEvt) textSto[7];
static QEvtPtr ctrlQ[8], sensorQ[6], servoQ[12], consoleQ[16], trajQ[12];
static QEvt const txDoneEvt = QEVT_INITIALIZER(TX_DONE_SIG);
static QEvt const auxDoneEvt = QEVT_INITIALIZER(AUX_DONE_SIG);

void host_run(void)
{
  for (;;) {
    if (host_dispatch_one()) {
      continue;
    }
    if (fake_con_tx_pending) {
      fake_con_tx_pending--;
      QACTIVE_POST(AO_Console, &txDoneEvt, NULL);
      continue;
    }
    if (fake_aux_tx_pending) {
      fake_aux_tx_pending--;
      QACTIVE_POST(AO_Console, &auxDoneEvt, NULL);
      continue;
    }
    break;
  }
}

void host_ms(uint32_t n)
{
  while (n-- != 0u) {
    fake_time_now_ms++;
    QTIMEEVT_TICK_X(0U, NULL);
    host_run();
  }
}

void host_boot(void)
{
  fake_hw_init(&g_fake);
  fake_time_step_ms = 0; /* час іде лише тіками host_ms */
  if (host_before_start != NULL) {
    host_before_start(&g_fake);
  }
  g_tick_us = 1000u;
  memset(&g_meas, 0, sizeof g_meas);
  meas_init(48u, APP_IMU_PERIOD_US);
  QF_init();
  QF_poolInit(smallSto, sizeof smallSto, sizeof smallSto[0]);
  QF_poolInit(textSto, sizeof textSto, sizeof textSto[0]);
  Traj_ctor(&g_fake.hw);
  Servo_ctor(&g_fake.hw);
  Sensor_ctor(&g_fake.hw);
  Controller_ctor(&g_fake.hw);
  Console_ctor(&g_fake.hw);
  QActive_start(AO_Traj, PRIO_TRAJ, trajQ, Q_DIM(trajQ), NULL, 0, NULL);
  QActive_start(AO_Servo, PRIO_SERVO, servoQ, Q_DIM(servoQ), NULL, 0, NULL);
  QActive_start(AO_Sensor, PRIO_SENSOR, sensorQ, Q_DIM(sensorQ), NULL, 0, NULL);
  QActive_start(AO_Controller, PRIO_CONTROLLER, ctrlQ, Q_DIM(ctrlQ), NULL, 0, NULL);
  QActive_start(AO_Console, PRIO_CONSOLE, consoleQ, Q_DIM(consoleQ), NULL, 0, NULL);
  host_run();
  for (int i = 0; i < 400 && strstr(fake_con, "READY") == NULL; i++) {
    host_ms(1); /* самотест чекає MPU6050_STARTUP_MS і BUSY флеш */
  }
}

void host_line(const char *s)
{
  LineEvt *l = Q_NEW(LineEvt, LINE_SIG);
  memset(l->s, 0, sizeof l->s);
  size_t n = strlen(s);
  l->overflow = n >= sizeof l->s;
  memcpy(l->s, s, l->overflow ? sizeof l->s - 1u : n);
  l->stamped = 1;
  l->t_eol = g_fake.hw.cycles();
  QACTIVE_POST(AO_Console, &l->super, NULL);
  host_run();
}

void host_press(uint32_t hold_ms)
{
  StampEvt *b = Q_NEW(StampEvt, BUTTON_SIG);
  b->t = g_fake.hw.cycles();
  fake_button = 1;
  fake_btn_armed = 0;
  QACTIVE_POST(AO_Controller, &b->super, NULL);
  host_run();
  host_ms(hold_ms);
  fake_button = 0;
  host_ms(60); /* два опитування брязкоту по 20 мс */
}

size_t host_mark(void) { return fake_con_len; }

int host_expect_error(void (*fn)(void))
{
  jmp_buf jb;
  host_err_module = NULL;
  host_err_jmp = &jb;
  int hit = setjmp(jb);
  if (!hit) {
    fn();
  }
  host_err_jmp = NULL;
  return hit;
}
