#include "cli.h"

#include <string.h>

#define MAX_TOKENS 4

/* Власні lower і розбір числа замість ctype/strtol: таблиця _ctype_ і strtol займали 0,7 КБ флеш (ЛР4) */
static char lower(char c) { return (c >= 'A' && c <= 'Z') ? (char)(c - 'A' + 'a') : c; }

static int token_eq(const char *a, const char *b)
{
  while (*a && *b) {
    if (lower(*a) != lower(*b)) {
      return 0;
    }
    a++;
    b++;
  }
  return *a == *b;
}

static int split(char *s, char *tok[], int max)
{
  int n = 0;
  while (*s && n < max) {
    while (*s == ' ' || *s == '\t') {
      *s++ = '\0';
    }
    if (*s == '\0') {
      break;
    }
    tok[n++] = s;
    while (*s && *s != ' ' && *s != '\t') {
      s++;
    }
  }
  while (*s == ' ' || *s == '\t') {
    *s++ = '\0';
  }
  return *s ? -1 : n; /* -1: забагато токенів */
}

/** Десяткове ціле зі знаком; увесь токен — число, інакше 0. */
static int parse_int(const char *s, int32_t *out)
{
  int neg = *s == '-';
  if (*s == '-' || *s == '+') {
    s++;
  }
  if (*s == '\0') {
    return 0;
  }
  uint32_t v = 0;
  for (; *s != '\0'; s++) {
    if (*s < '0' || *s > '9' || v > 214748364u) {
      return 0;
    }
    v = v * 10u + (uint32_t)(*s - '0');
  }
  *out = neg ? -(int32_t)v : (int32_t)v;
  return 1;
}

/* Команди без числових аргументів: «слово» або «слово аргумент», по рядку з нулем на кінці; ids — у тому
 * самому порядку. Один рядок замість таблиці вказівників — менше флеш (ЛР5, docs/qp-design.md) */
static const char fixed[] =
    "help\0selftest\0status\0cal\0dump\0erase\0stats\0stats reset\0hist\0mem\0evt\0perfcal\0reset\0"
    "mode live\0mode hold\0mode rec\0mode play\0cap i2c\0cap spi\0cap pwm\0cap uart\0cap anomaly\0"
    "fault powerloss\0tasks\0stack\0heap\0ctxsw\0trace\0fault invmutex\0fault invsem\0fault starve\0"
    "fault qflood\0qstat\0";
static const uint8_t fixed_id[] = {
  CLI_HELP, CLI_SELFTEST, CLI_STATUS, CLI_CAL, CLI_DUMP, CLI_ERASE, CLI_STATS, CLI_STATS_RESET, CLI_HIST, CLI_MEM,
  CLI_EVT, CLI_PERFCAL, CLI_RESET, CLI_MODE_LIVE, CLI_MODE_HOLD, CLI_MODE_REC, CLI_MODE_PLAY, CLI_CAP_I2C,
  CLI_CAP_SPI, CLI_CAP_PWM, CLI_CAP_UART, CLI_CAP_ANOMALY, CLI_FAULT_POWERLOSS, CLI_TASKS, CLI_STACK, CLI_HEAP,
  CLI_CTXSW, CLI_TRACE, CLI_FAULT_INV_MUTEX, CLI_FAULT_INV_SEM, CLI_FAULT_STARVE, CLI_FAULT_QFLOOD, CLI_QSTAT,
};

/** Токен дорівнює слову e (до пробілу або кінця, без урахування регістру): кінець слова в e, інакше NULL. */
static const char *word_eq(const char *tok, const char *e)
{
  while (*tok != '\0' && lower(*tok) == *e) {
    tok++;
    e++;
  }
  return (*tok == '\0' && (*e == ' ' || *e == '\0')) ? e : NULL;
}

cli_cmd_t cli_parse(const char *line)
{
  cli_cmd_t c = { CLI_NONE, 0, 0, 0 };
  char buf[CLI_LINE_MAX];
  char *t[MAX_TOKENS];
  size_t len = strlen(line);
  if (len >= sizeof buf) {
    c.id = CLI_ERROR;
    return c;
  }
  memcpy(buf, line, len + 1);
  int n = split(buf, t, MAX_TOKENS);
  if (n == 0) {
    return c;
  }
  c.id = CLI_ERROR;
  if (n < 0) {
    return c;
  }
  const char *e = fixed;
  for (size_t i = 0; i < sizeof fixed_id; i++) {
    const char *w = word_eq(t[0], e);
    if (w != NULL && (*w == '\0' ? n == 1 : (n == 2 && word_eq(t[1], w + 1) != NULL))) {
      c.id = (cli_cmd_id_t)fixed_id[i];
      return c;
    }
    while (*e++ != '\0') { /* наступний запис */
    }
  }
  int32_t v;
  if (n == 3 && token_eq(t[0], "servo")) {
    int which = token_eq(t[1], "pan") ? 0 : (token_eq(t[1], "tilt") ? 1 : -1);
    if (which >= 0 && parse_int(t[2], &v) && v >= 0 && v <= 180) {
      c.id = CLI_SERVO;
      c.servo_index = (uint8_t)which;
      c.value = v;
    }
  } else if (n == 3 && token_eq(t[0], "limits")) {
    int32_t hi;
    if (parse_int(t[1], &v) && parse_int(t[2], &hi)) {
      c.id = CLI_LIMITS;
      c.value = v;
      c.value2 = hi;
    }
  } else if (n == 2 && token_eq(t[0], "rate") && parse_int(t[1], &v)) {
    c.id = CLI_RATE;
    c.value = v;
  }
  return c;
}

int cli_feed(cli_reader_t *r, char ch)
{
  if (r->complete) { /* попередній рядок уже віддано — починаємо новий */
    r->len = 0;
    r->overflow = 0;
    r->complete = 0;
  }
  if (ch == '\r' || ch == '\n') {
    if (r->len == 0 && !r->overflow) {
      return 0; /* порожній рядок або друга половина "\r\n" */
    }
    r->buf[r->len] = '\0';
    r->complete = 1;
    return 1;
  }
  if (r->len + 1 < sizeof r->buf) {
    r->buf[r->len++] = ch;
  } else {
    r->overflow = 1;
  }
  return 0;
}
