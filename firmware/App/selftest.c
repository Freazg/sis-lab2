#include "selftest.h"

#include <stdarg.h>

#include "app_io.h"
#include "meas.h"

void st_verdict(QActive *me, StEvt *r, const char *dev, bool ok, const char *fmt, ...)
{
  Q_UNUSED_PAR(me); /* відправник потрібен лише QS */
  if (ok) {
    r->pass++;
  } else {
    r->fail++;
  }
  TextEvt *t = Q_NEW_X(TextEvt, 1U, TEXT_SIG);
  if (t == NULL) {
    meas_inc(&g_meas.lost_logs);
    return;
  }
  int n = app_format(t->s, sizeof t->s, "ST,dev=%s,res=%s,", dev, ok ? "PASS" : "FAIL");
  va_list ap;
  va_start(ap, fmt);
  n += app_vformat(t->s + n, sizeof t->s - (size_t)n, fmt, ap);
  va_end(ap);
  t->len = (uint8_t)((size_t)n < sizeof t->s ? (size_t)n : sizeof t->s - 1u);
  t->ack = NULL;
  QACTIVE_POST(AO_Console, &t->super, me);
}

void selftest_flash_pattern(uint8_t *buf, uint32_t len, uint8_t seed)
{
  for (uint32_t i = 0; i < len; i++) {
    buf[i] = (uint8_t)(i * 37u + seed);
  }
}

/* ---- MCU (Console) -------------------------------------------------------- */
void st_check_mcu(QActive *me, const app_hw_t *hw, StEvt *r)
{
  st_verdict(me, r, "MCU", hw->sysclk_hz == 48000000u, "board=%s,sysclk_hz=%lu\r\n", hw->board_name,
             (unsigned long)hw->sysclk_hz);
}

/* ---- MPU-6050 (Sensor, власник I2C1) ---------------------------------------- */
static void mpu_fail(QActive *me, const app_hw_t *hw, StEvt *r, dev_status_t st)
{
  const mpu6050_t *m = hw->mpu;
  st_verdict(me, r, "MPU6050", false, "bus=I2C1,addr=0x%02X,who=0x%02X,err=%s\r\n", m->addr, m->who_am_i,
             dev_status_str(st));
}

bool st_mpu_begin(QActive *me, const app_hw_t *hw, StEvt *r)
{
  dev_status_t st = mpu6050_probe(hw->mpu, hw->i2c, hw->time, MPU6050_ADDR_AD0_LOW);
  if (st == DEV_OK) {
    st = mpu6050_reset(hw->mpu);
  }
  if (st != DEV_OK) {
    mpu_fail(me, hw, r, st);
    return false;
  }
  return true;
}

void st_mpu_finish(QActive *me, const app_hw_t *hw, StEvt *r)
{
  mpu6050_t *m = hw->mpu;
  mpu6050_raw_t raw;
  dev_status_t st = mpu6050_configure(m);
  if (st == DEV_OK) {
    st = mpu6050_read_raw(m, &raw);
  }
  if (st != DEV_OK) {
    mpu_fail(me, hw, r, st);
    return;
  }
  mpu6050_data_t v;
  mpu6050_convert(&raw, &v);
  int32_t norm = (int32_t)mpu6050_accel_norm_mg(&v);
  int32_t dev_mg = norm - ST_ACCEL_NORM_MG;
  int ok_a = dev_mg <= ST_ACCEL_TOL_MG && dev_mg >= -ST_ACCEL_TOL_MG;
  int ok_g = 1;
  for (int i = 0; i < 3; i++) {
    if (v.gyro_mdps[i] > ST_GYRO_MAX_MDPS || v.gyro_mdps[i] < -ST_GYRO_MAX_MDPS) {
      ok_g = 0;
    }
  }
  int ok_t = v.temp_cdeg >= ST_TEMP_MIN_CDEG && v.temp_cdeg <= ST_TEMP_MAX_CDEG;
  st_verdict(me, r, "MPU6050", ok_a && ok_g && ok_t,
             "bus=I2C1,addr=0x%02X,who=0x%02X,acc_mg=%ld/%ld/%ld,norm_mg=%ld,dev_mg=%ld,"
             "gyro_mdps=%ld/%ld/%ld,temp_cdeg=%ld,chk=%c%c%c\r\n",
             m->addr, m->who_am_i, (long)v.accel_mg[0], (long)v.accel_mg[1], (long)v.accel_mg[2], (long)norm,
             (long)dev_mg, (long)v.gyro_mdps[0], (long)v.gyro_mdps[1], (long)v.gyro_mdps[2], (long)v.temp_cdeg,
             ok_a ? 'A' : 'a', ok_g ? 'G' : 'g', ok_t ? 'T' : 't');
}

/* ---- SG92R ×2 (Servo, власник TIM3) ---------------------------------------- */
void st_check_servo(QActive *me, const app_hw_t *hw, StEvt *r, const char *pwm_name, servo_t *s)
{
  static const uint32_t angles[3] = { 0, 180, 90 };
  uint32_t got[3] = { 0 };
  uint32_t lim_lo = s->lim_lo_deg;
  uint32_t lim_hi = s->lim_hi_deg;
  servo_set_limits(s, 0, 180); /* перевіряється весь діапазон; межі FR-04 повертаються нижче */
  int ok = s->pwm->get_period_us(s->pwm->ctx) == SERVO_PERIOD_US;
  for (int i = 0; i < 3; i++) {
    uint32_t want = servo_set_deg(s, (int32_t)angles[i]);
    got[i] = s->pwm->get_pulse_us(s->pwm->ctx);
    if (got[i] + ST_PULSE_TOL_US < want || got[i] > want + ST_PULSE_TOL_US) {
      ok = 0;
    }
  }
  servo_set_limits(s, lim_lo, lim_hi);
  st_verdict(me, r, s == hw->servo_pan ? "SERVO_PAN" : "SERVO_TILT", ok,
             "pwm=%s,period_us=%lu,pulse_us_0deg=%lu,pulse_us_180deg=%lu,pulse_us_90deg=%lu\r\n", pwm_name,
             (unsigned long)s->pwm->get_period_us(s->pwm->ctx), (unsigned long)got[0], (unsigned long)got[1],
             (unsigned long)got[2]);
}

/* ---- LED ×2, B1 (Controller) --------------------------------------------------- */
void st_check_leds(QActive *me, const app_hw_t *hw, StEvt *r)
{
  static const char *const names[APP_LED_COUNT] = { "LED_LIVE", "LED_REC" };
  for (int i = 0; i < APP_LED_COUNT; i++) {
    hw->led_set((app_led_t)i, true);
    int on = hw->led_get((app_led_t)i);
    hw->led_set((app_led_t)i, false);
    int off = !hw->led_get((app_led_t)i);
    st_verdict(me, r, names[i], on && off, "readback_on=%d,readback_off=%d\r\n", on, off);
  }
}

void st_check_button(QActive *me, const app_hw_t *hw, StEvt *r)
{
  int pressed = hw->button_pressed();
  st_verdict(me, r, "BTN_B1", !pressed, "pin=PC13,idle=%s\r\n", pressed ? "pressed" : "released");
}
