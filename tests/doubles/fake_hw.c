#include "fake_hw.h"

#include <string.h>

#include "app_io.h"
#include "fake_time.h"
#include "selftest.h"

char fake_con[262144];
size_t fake_con_len;
char fake_aux[512];
int fake_con_tx_pending;
int fake_aux_tx_pending;
int fake_leds[APP_LED_COUNT];
int fake_led_stuck[APP_LED_COUNT];
int fake_button;
int fake_btn_armed;
int fake_mark_edges;
int fake_recovered;
uint32_t fake_cycles_extra;
int fake_probe_edges[4];
int fake_resets;
uint32_t fake_rx_dropped;
int fake_os_reports;

static uint32_t pulse[2];
static void pwm_set(void *ctx, uint32_t us) { pulse[(intptr_t)ctx] = us; }
static uint32_t pwm_get(void *ctx) { return pulse[(intptr_t)ctx]; }
static uint32_t pwm_period(void *ctx) { (void)ctx; return 20000; }
static const pwm_out_t pwm_pan = { pwm_set, pwm_get, pwm_period, (void *)0 };
static const pwm_out_t pwm_tilt = { pwm_set, pwm_get, pwm_period, (void *)1 };

static void led_set(app_led_t l, bool on)
{
  if (!fake_led_stuck[l]) {
    fake_leds[l] = on;
  }
}
static bool led_get(app_led_t l) { return fake_leds[l] != 0; }
static bool button_pressed(void) { return fake_button != 0; }
static void mark(bool level) { fake_mark_edges += level ? 1 : 0; }

static void con_tx_start(const char *s, size_t len)
{
  if (fake_con_len + len < sizeof fake_con) {
    memcpy(&fake_con[fake_con_len], s, len);
    fake_con_len += len;
    fake_con[fake_con_len] = '\0';
  }
  fake_con_tx_pending++;
}

static void aux_tx_start(const char *s, size_t len)
{
  size_t n = len < sizeof fake_aux - 1 ? len : sizeof fake_aux - 1;
  memcpy(fake_aux, s, n);
  fake_aux[n] = '\0';
  fake_aux_tx_pending++;
}

static void btn_arm(void) { fake_btn_armed = 1; }

static dev_status_t mem_read_restart(uint8_t addr7, uint8_t reg, uint8_t *val)
{
  (void)addr7;
  (void)reg;
  *val = 0;
  return DEV_ERR_TIMEOUT; /* як у Wokwi: repeated START не підтримується */
}

static void recover(void) { fake_recovered++; }
static uint32_t cycles(void) { return fake_time_now_ms * 48000u + fake_cycles_extra; }
static uint32_t micros(void) { return fake_time_now_ms * 1000u + fake_cycles_extra / 48u; }
static uint32_t cal_loop(void) { return 1750u; }
static void probe(unsigned n, bool level) { fake_probe_edges[n] += level ? 1 : 0; }
static uint32_t rx_dropped(void) { return fake_rx_dropped; }
static uint32_t stack_used(void) { return 800u; }
static uint32_t stack_size(void) { return 1024u; }
static void do_reset(void) { fake_resets++; }

/** Метрики ОС — у прошивці з App/bsp.c (FreeRTOS); тут — два рядки, щоб перевірити звіт Console. */
static size_t os_report(int id, unsigned part, char *buf, size_t size)
{
  if (part == 0u) {
    fake_os_reports++;
  }
  return part < 2u ? (size_t)app_format(buf, size, "OS,id=%d,part=%u\r\n", id, part) : 0u;
}

void fake_hw_init(fake_hw_t *f)
{
  static const uint8_t rest[14] = { 0, 0, 0, 0, 0x40, 0x00, 0xEF, 0x5C, 0, 0, 0, 0, 0, 0 };
  memset(f, 0, sizeof *f);
  fake_con_len = 0;
  fake_con[0] = '\0';
  fake_aux[0] = '\0';
  fake_con_tx_pending = 0;
  fake_aux_tx_pending = 0;
  memset(fake_leds, 0, sizeof fake_leds);
  memset(fake_led_stuck, 0, sizeof fake_led_stuck);
  fake_button = 0;
  fake_btn_armed = 0;
  fake_mark_edges = 0;
  fake_recovered = 0;
  fake_cycles_extra = 0;
  memset(fake_probe_edges, 0, sizeof fake_probe_edges);
  fake_resets = 0;
  fake_rx_dropped = 0;
  fake_os_reports = 0;
  fake_time_reset();

  fake_i2c_init_mpu6050(&f->i2c_fake);
  fake_i2c_set_burst(&f->i2c_fake, rest);
  f->i2c = fake_i2c_bus(&f->i2c_fake);
  fake_spiflash_init(&f->flash_fake, ST_FLASH_TEST_ADDR);
  f->spi = fake_spiflash_bus(&f->flash_fake);
  servo_init(&f->pan, &pwm_pan, SERVO_DEFAULT_MIN_US, SERVO_DEFAULT_MAX_US);
  servo_init(&f->tilt, &pwm_tilt, SERVO_DEFAULT_MIN_US, SERVO_DEFAULT_MAX_US);

  f->hw = (app_hw_t){
    .i2c = &f->i2c, .spi = &f->spi, .time = &fake_time,
    .mpu = &f->mpu, .flash = &f->flash, .servo_pan = &f->pan, .servo_tilt = &f->tilt,
    .led_set = led_set, .led_get = led_get, .button_pressed = button_pressed, .mark = mark,
    .con_tx_start = con_tx_start, .aux_tx_start = aux_tx_start, .btn_arm = btn_arm,
    .i2c_mem_read_restart = mem_read_restart, .i2c_recover = recover,
    .cycles = cycles, .micros = micros, .cal_loop = cal_loop, .probe = probe, .rx_dropped = rx_dropped,
    .stack_used = stack_used, .stack_size = stack_size, .reset = do_reset, .os_report = os_report,
    .sysclk_hz = 48000000u, .tick_us = 1000u, .board_name = "FAKE", .fw_version = "test", .fw_git = "deadbeef",
  };
}

int fake_con_count(const char *needle)
{
  int n = 0;
  size_t l = strlen(needle);
  for (const char *p = fake_con; (p = strstr(p, needle)) != NULL; p += l) {
    n++;
  }
  return n;
}

const char *fake_con_since(size_t mark) { return &fake_con[mark]; }
