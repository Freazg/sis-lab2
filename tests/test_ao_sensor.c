/**
 * @file    test_ao_sensor.c
 * @brief   ЛР5: Sensor (втрата і відновлення IMU, FR-10; рух і e2e, FR-03), відкладення подій у Controller, межі QP —
 *          вичерпання пулу тексту і переповнення черги AO (Q_onError, методичка §9.3, сценарії 4–5).
 */
#include <string.h>

#include "ao_host.h"
#include "meas.h"
#include "unity.h"

void setUp(void) {}
void tearDown(void) {}

static void line(const char *s)
{
  host_line(s);
  host_ms(5);
}

static void test_imu_lost_and_restored(void)
{
  host_boot();
  host_ms(100);
  g_fake.i2c_fake.dev_addr = 0x00; /* сенсор не відповідає (NACK) */
  host_ms(160);
  TEST_ASSERT_NOT_NULL(strstr(fake_con, "ERR,IMU lost,t_ms="));
  TEST_ASSERT_GREATER_THAN(0, fake_recovered);
  TEST_ASSERT_GREATER_THAN(20, (int)g_meas.imu_err);
  size_t m = host_mark();
  line("status");
  TEST_ASSERT_NOT_NULL(strstr(fake_con_since(m), "imu=LOST"));
  line("cal"); /* калібрування почнеться, коли сенсор повернеться */
  g_fake.i2c_fake.dev_addr = 0x68;
  host_ms(150);
  TEST_ASSERT_NOT_NULL(strstr(fake_con, "IMU,restored,t_ms="));
  host_ms(APP_CAL_SAMPLES * 5u + 50u);
  TEST_ASSERT_NOT_NULL(strstr(fake_con, "CAL,done"));
}

static void test_short_failure_is_not_loss(void)
{
  size_t m = host_mark();
  g_fake.i2c_fake.fail_on_call = g_fake.i2c_fake.calls + 1; /* один збій читання */
  g_fake.i2c_fake.fail_status = DEV_ERR_TIMEOUT;
  host_ms(50);
  TEST_ASSERT_NULL(strstr(fake_con_since(m), "IMU lost"));
}

static void test_motion_reaches_servo(void)
{
  static const uint8_t tilt[14] = { 0x20, 0x00, 0, 0, 0x38, 0x00, 0xEF, 0x5C, 0, 0, 0, 0, 0, 0 };
  uint32_t e2e = g_meas.st[APP_ST_E2E].count;
  fake_i2c_set_burst(&g_fake.i2c_fake, tilt); /* стрибок прискорення > 100 mg: рух (FR-03) */
  host_ms(200);
  TEST_ASSERT_GREATER_THAN(e2e, g_meas.st[APP_ST_E2E].count);
  TEST_ASSERT_GREATER_THAN(0, fake_mark_edges);
  TEST_ASSERT_TRUE(g_fake.pan.angle_cdeg != 9000 || g_fake.tilt.angle_cdeg != 9000); /* приводи рушили */
}

static void test_button_during_starting_is_deferred(void)
{
  line("mode hold");
  size_t m = host_mark();
  host_press(1); /* HOLD -> REC: Controller чекає стирання в starting */
  host_press(1); /* NEXT відкладено і виконано після входу в REC */
  host_ms(100);
  const char *p = strstr(fake_con_since(m), "MODE,REC");
  TEST_ASSERT_NOT_NULL(p);
  TEST_ASSERT_NOT_NULL(strstr(p, "REC,DONE"));
  line("mode live");
}

static void test_text_pool_exhaustion_counts_lost_logs(void)
{
  uint32_t lost = g_meas.lost_logs;
  for (int i = 0; i < 20; i++) {
    ao_print(AO_Sensor, "X,%d\r\n", i); /* без диспетчеризації: пул тексту (7) вичерпується */
  }
  TEST_ASSERT_GREATER_THAN(lost, g_meas.lost_logs);
  host_run();
}

static void overflow_controller_queue(void)
{
  static QEvt const ping = QEVT_INITIALIZER(PING_SIG);
  for (int i = 0; i < 20; i++) {
    QACTIVE_POST(AO_Controller, &ping, NULL); /* черга 8: QACTIVE_POST без запасу -> Q_onError */
  }
}

static void test_queue_overflow_hits_q_onerror(void)
{
  TEST_ASSERT_TRUE(host_expect_error(overflow_controller_queue));
  TEST_ASSERT_NOT_NULL(host_err_module);
  TEST_ASSERT_EQUAL_STRING("qf_actq", host_err_module);
}

int main(void)
{
  UNITY_BEGIN();
  RUN_TEST(test_imu_lost_and_restored);
  RUN_TEST(test_short_failure_is_not_loss);
  RUN_TEST(test_motion_reaches_servo);
  RUN_TEST(test_button_during_starting_is_deferred);
  RUN_TEST(test_text_pool_exhaustion_counts_lost_logs);
  RUN_TEST(test_queue_overflow_hits_q_onerror);
  return UNITY_END();
}
