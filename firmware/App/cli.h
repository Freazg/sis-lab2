/**
 * @file    cli.h
 * @brief   Розбір команд консолі (чиста логіка, без вводу/виводу).
 *
 * Команди (одна на рядок, регістр не важливий):
 *   help | selftest | status | cal | dump | erase       — FR-09
 *   mode live|hold|rec|play | limits <min> <max>        — FR-06, FR-09
 *   servo pan|tilt <0..180>
 *   cap i2c|spi|pwm|uart|anomaly                        — транзакції для логічного аналізатора (ЛР2)
 *   stats | stats reset | hist | mem | evt | perfcal    — вимірювання (ЛР3)
 *   rate <hz> | reset | fault powerloss                 — сценарії 6.2
 *   tasks | stack | heap | ctxsw | trace                — метрики ОС (ЛР4 §6)
 *   fault invmutex|invsem|starve|qflood                 — сценарії ОС (ЛР4 §7.2)
 *   qstat                                               — черги, пули, відкладені події (ЛР5 §8.4)
 */
#ifndef CLI_H
#define CLI_H

#include <stddef.h>
#include <stdint.h>

#define CLI_LINE_MAX 48

typedef enum {
  CLI_NONE = 0,
  CLI_HELP,
  CLI_SELFTEST,
  CLI_STATUS,
  CLI_MODE_LIVE,
  CLI_MODE_HOLD,
  CLI_MODE_REC,
  CLI_MODE_PLAY,
  CLI_CAL,
  CLI_LIMITS,
  CLI_DUMP,
  CLI_ERASE,
  CLI_STATS,
  CLI_STATS_RESET,
  CLI_HIST,
  CLI_MEM,
  CLI_EVT,
  CLI_PERFCAL,
  CLI_RATE,
  CLI_RESET,
  CLI_FAULT_POWERLOSS,
  CLI_SERVO,
  CLI_CAP_I2C,
  CLI_CAP_SPI,
  CLI_CAP_PWM,
  CLI_CAP_UART,
  CLI_CAP_ANOMALY,
  CLI_TASKS,
  CLI_STACK,
  CLI_HEAP,
  CLI_CTXSW,
  CLI_TRACE,
  CLI_FAULT_INV_MUTEX,
  CLI_FAULT_INV_SEM,
  CLI_FAULT_STARVE,
  CLI_FAULT_QFLOOD,
  CLI_QSTAT, /* ЛР5 §8.4: заповненість черг AO, пулів і черг відкладених подій */
  CLI_ERROR
} cli_cmd_id_t;

typedef struct {
  cli_cmd_id_t id;
  uint8_t servo_index; /**< 0 = pan, 1 = tilt */
  int32_t value;
  int32_t value2;
} cli_cmd_t;

/** Розібрати один рядок (без '\n'). Порожній рядок -> CLI_NONE. */
cli_cmd_t cli_parse(const char *line);

/**
 * Накопичувач рядка: повертає 1, коли рядок завершено ('\r' або '\n'); рядок у buf
 * дійсний до наступного виклику — тоді читач сам починає новий рядок.
 */
typedef struct {
  char buf[CLI_LINE_MAX];
  size_t len;
  uint8_t overflow;
  uint8_t complete;
} cli_reader_t;

int cli_feed(cli_reader_t *r, char c);

#endif /* CLI_H */
