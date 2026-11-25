/**
 * @file    ao_util.c
 * @brief   Спільні дрібниці AO: текст для Console, переведення часу в тіки, розсилка команд.
 */
#include <stdarg.h>
#include <string.h>

#include "ao.h"
#include "app_io.h"
#include "meas.h"

uint32_t g_tick_us = 1000u;

uint32_t ao_ms(uint32_t ms)
{
  uint32_t t = (ms * 1000u + g_tick_us - 1u) / g_tick_us; /* вгору: таймаут не коротший за заданий */
  return t == 0u ? 1u : t;
}

uint32_t ao_us_ticks(uint32_t us)
{
  uint32_t t = (us + g_tick_us / 2u) / g_tick_us;
  return t == 0u ? 1u : t;
}

void ao_printf(const char *fmt, ...)
{
  /* Запас 1 блок: останній блок пулу лишається для рядків команд (LineEvt) */
  TextEvt *t = Q_NEW_X(TextEvt, 1U, TEXT_SIG);
  if (t == NULL) {
    meas_inc(&g_meas.lost_logs);
    return;
  }
  va_list ap;
  va_start(ap, fmt);
  int n = app_vformat(t->s, sizeof t->s, fmt, ap);
  va_end(ap);
  t->len = (uint8_t)((size_t)n < sizeof t->s ? (size_t)n : sizeof t->s - 1u); /* обрізання як у ЛР4 */
  t->ack = NULL;
  QACTIVE_POST(AO_Console, &t->super, NULL);
}

void ao_post_cmd(QActive *to, const cli_cmd_t *cmd, QActive *sender)
{
  Q_UNUSED_PAR(sender); /* відправник потрібен лише QS */
  CmdEvt *e = Q_NEW(CmdEvt, CMD_SIG);
  e->cmd = *cmd;
  QACTIVE_POST(to, &e->super, sender);
}

const char *ao_mode_name(uint8_t m)
{
  static const char *const names[] = { "LIVE", "HOLD", "REC", "PLAY" };
  return names[m];
}

QEvt *ao_clone(QEvt const *e, uint_fast16_t size)
{
  QEvt *c = QF_newX_(size, QF_NO_MARGIN, e->sig);
  memcpy((uint8_t *)c + sizeof(QEvt), (uint8_t const *)e + sizeof(QEvt), size - sizeof(QEvt));
  return c;
}
