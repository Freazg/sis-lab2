#include "meas.h"

#include "ao.h"

meas_t g_meas;

void meas_init(uint32_t cyc_per_us, uint32_t imu_period_us)
{
  g_meas.cyc_per_us = cyc_per_us;
  meas_reset(imu_period_us);
}

void meas_add(app_stat_t id, uint32_t cycles)
{
  QF_CRIT_STAT
  QF_CRIT_ENTRY();
  perf_add(&g_meas.st[id], cycles);
  QF_CRIT_EXIT();
}

void meas_jitter(meas_jit_t j, uint32_t now)
{
  QF_CRIT_STAT
  QF_CRIT_ENTRY();
  if (g_meas.jit_prev_valid[j]) {
    perf_jitter_add(&g_meas.jit[j], (now - g_meas.jit_prev[j]) / g_meas.cyc_per_us);
  }
  g_meas.jit_prev[j] = now;
  g_meas.jit_prev_valid[j] = 1;
  QF_CRIT_EXIT();
}

void meas_evt(app_event_t id, uint32_t t_us)
{
  QF_CRIT_STAT
  QF_CRIT_ENTRY(); /* журнал пишуть кілька AO */
  app_evt_t *e = &g_meas.evt[g_meas.evt_n & (APP_EVT_LOG - 1u)];
  e->t_us = t_us;
  e->id = id;
  g_meas.evt_n++;
  QF_CRIT_EXIT();
}

void meas_load(uint8_t pct)
{
  g_meas.load_last = pct;
  if (g_meas.load_min > pct) {
    g_meas.load_min = pct;
  }
  if (g_meas.load_max < pct) {
    g_meas.load_max = pct;
  }
}

void meas_reset(uint32_t imu_period_us)
{
  QF_CRIT_STAT
  QF_CRIT_ENTRY();
  for (unsigned i = 0; i < APP_ST_COUNT; i++) {
    g_meas.st[i] = (perf_stat_t){ 0, 0, 0, 0 };
  }
  perf_jitter_reset(&g_meas.jit[MEAS_JIT_IMU], imu_period_us, APP_IMU_TOL_US);
  perf_jitter_reset(&g_meas.jit[MEAS_JIT_SERVO], APP_SERVO_PERIOD_US, APP_IMU_TOL_US);
  g_meas.jit_prev_valid[MEAS_JIT_IMU] = 0;
  g_meas.jit_prev_valid[MEAS_JIT_SERVO] = 0;
  g_meas.load_last = 0;
  g_meas.load_min = 100;
  g_meas.load_max = 0;
  QF_CRIT_EXIT();
}

void meas_snapshot_stat(app_stat_t id, perf_stat_t *out)
{
  QF_CRIT_STAT
  QF_CRIT_ENTRY();
  *out = g_meas.st[id];
  QF_CRIT_EXIT();
}

void meas_inc(uint32_t *ctr)
{
  QF_CRIT_STAT
  QF_CRIT_ENTRY();
  (*ctr)++;
  QF_CRIT_EXIT();
}

void meas_defer_register(const char *name, const QEQueue *q)
{
  if (g_meas.ndefer < Q_DIM(g_meas.defer)) {
    g_meas.defer[g_meas.ndefer].name = name;
    g_meas.defer[g_meas.ndefer].q = q;
    g_meas.ndefer++;
  }
}
