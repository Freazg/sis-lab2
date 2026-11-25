/**
 * @file    test_ao_nompu.c
 * @brief   ЛР5, сценарій 6.2.7: MPU-6050 не відповідає при старті — самотест FAIL, Sensor стартує втраченим і
 *          відновлюється, коли сенсор з'являється (FR-10).
 */
#include <string.h>

#include "ao_host.h"
#include "unity.h"

void setUp(void) {}
void tearDown(void) {}

static void no_mpu(fake_hw_t *f) { f->i2c_fake.dev_addr = 0x00; }

static void test_boot_without_sensor(void)
{
  host_before_start = no_mpu;
  host_boot();
  TEST_ASSERT_NOT_NULL(strstr(fake_con, "ST,dev=MPU6050,res=FAIL"));
  TEST_ASSERT_NOT_NULL(strstr(fake_con, "ST,dev=SUMMARY,res=FAIL,pass=8,fail=1"));
  TEST_ASSERT_NOT_NULL(strstr(fake_con, "READY"));
  host_ms(100);
  TEST_ASSERT_NULL(strstr(fake_con, "ERR,IMU lost")); /* втрачений з самого старту: як у ЛР4, без повідомлення */
  g_fake.i2c_fake.dev_addr = 0x68;
  host_ms(300);
  TEST_ASSERT_NOT_NULL(strstr(fake_con, "IMU,restored"));
  TEST_ASSERT_NOT_NULL(strstr(fake_con, "BOOT,first_imu_us="));
}

int main(void)
{
  UNITY_BEGIN();
  RUN_TEST(test_boot_without_sensor);
  return UNITY_END();
}
