/**
 * @file    test_ao_session.c
 * @brief   ЛР5: сеанс прошивки на QP/C (п'ять AO) на хості — старт, команди Console, режими з кнопкою, запис і
 *          відтворення траєкторії на fake W25Q64, dump і erase. Тести йдуть по черзі в одному сеансі (AO — статичні
 *          об'єкти, як у прошивці): кожен продовжує стан попереднього.
 */
#include <string.h>

#include "ao_host.h"
#include "fake_time.h"
#include "meas.h"
#include "unity.h"

void setUp(void) {}
void tearDown(void) {}

static void line_expect(const char *cmd, const char *want)
{
  size_t m = host_mark();
  host_line(cmd);
  host_ms(5);
  TEST_ASSERT_NOT_NULL_MESSAGE(strstr(fake_con_since(m), want), cmd);
}

static void test_boot_sequence(void)
{
  host_boot();
  const char *order[] = { "BOOT,fw=test,git=deadbeef,board=FAKE", "ST,dev=BEGIN", "ST,dev=MCU,res=PASS",
                          "ST,dev=MPU6050,res=PASS", "ST,dev=W25Q64,res=PASS", "ST,dev=SERVO_PAN,res=PASS",
                          "ST,dev=SERVO_TILT,res=PASS", "ST,dev=LED_LIVE,res=PASS", "ST,dev=LED_REC,res=PASS",
                          "ST,dev=BTN_B1,res=PASS", "ST,dev=FT232RL,res=PASS", "ST,dev=SUMMARY,res=PASS,pass=9,fail=0",
                          "TRAJ,session=0,pages=0,samples=0,torn=0", "MODE,LIVE", "READY" };
  const char *p = fake_con;
  for (unsigned i = 0; i < sizeof order / sizeof order[0]; i++) {
    const char *q = strstr(p, order[i]);
    TEST_ASSERT_NOT_NULL_MESSAGE(q, order[i]);
    p = q;
  }
  TEST_ASSERT_EQUAL_INT(1, fake_leds[APP_LED_LIVE]); /* FR-06: LIVE — зелений */
  TEST_ASSERT_EQUAL_INT(0, fake_leds[APP_LED_REC]);
  TEST_ASSERT_NOT_NULL(strstr(fake_aux, "FT232RL link check: FAKE test"));
  host_ms(20);
  TEST_ASSERT_EQUAL_INT(1, fake_con_count("BOOT,first_imu_us="));
}

static void test_status_and_simple_commands(void)
{
  line_expect("status", "STATUS,mode=LIVE,t_ms=");
  TEST_ASSERT_NOT_NULL(strstr(fake_con, "pan_cdeg=9000,tilt_cdeg=9000,imu=OK,rec=0"));
  line_expect("limits 20 160", "LIMITS,min=20,max=160");
  line_expect("limits 160 20", "ERR,limits");
  line_expect("servo pan 45", "SERVO,pan,deg=45,pulse_us=");
  line_expect("servo tilt 170", "SERVO,tilt,deg=160"); /* межа limits */
  line_expect("servo tilt 200", "ERR,unknown_command");
  line_expect("rate 5", "ERR,rate");
  line_expect("rate 250", "RATE,hz=250,period_us=4000");
  line_expect("rate 200", "RATE,hz=200,period_us=5000");
  line_expect("bogus", "ERR,unknown_command");
  line_expect("xxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxx", "ERR,unknown_command");
  line_expect("cap i2c", "ERR,cap_not_in_this_build");
  line_expect("mem", "STACK used=800 reserved=1024");
  line_expect("reset", "");
  TEST_ASSERT_EQUAL_INT(1, fake_resets);
}

static void test_reports(void)
{
  line_expect("help", "fault invmutex|invsem|starve|qflood qstat");
  line_expect("stats", "STATS,END");
  TEST_ASSERT_EQUAL_INT(1, fake_con_count("STAT name=e2e_latency"));
  TEST_ASSERT_EQUAL_INT(1, fake_con_count("JITTER name=servo"));
  TEST_ASSERT_GREATER_THAN(0, fake_con_count("HIST name=imu bin_us=100"));
  line_expect("stats reset", "STATS,RESET");
  line_expect("hist", "HIST name=imu bin_us=100");
  line_expect("evt", "EVT t_us=0 name=boot");
  line_expect("perfcal", "PERFCAL read_cyc=");
  TEST_ASSERT_NOT_NULL(strstr(fake_con, "PERFCAL loop500_cyc=1750"));
  line_expect("tasks", "OS,id=27,part=1");
  line_expect("qstat", "OS,id=");
  line_expect("ctxsw", "OS,id=");
  line_expect("fault qflood", "OS,id=");
  line_expect("status", "STATUS,mode=LIVE");
  TEST_ASSERT_GREATER_THAN(0, g_meas.st[APP_ST_CMD_LAT].count); /* час відповіді STATUS до кінця передачі */
}

static void test_runtime_selftest_and_cal(void)
{
  size_t m = host_mark();
  host_line("selftest");
  host_ms(300);
  TEST_ASSERT_NOT_NULL(strstr(fake_con_since(m), "ST,dev=SUMMARY"));
  line_expect("cal", "CAL,start");
  host_ms(APP_CAL_SAMPLES * 5u + 20u);
  TEST_ASSERT_NOT_NULL(strstr(fake_con, "CAL,done,pitch0_cdeg="));
}

static void test_button_cycles_modes(void)
{
  size_t m = host_mark();
  host_press(30); /* LIVE -> HOLD */
  TEST_ASSERT_NOT_NULL(strstr(fake_con_since(m), "MODE,HOLD"));
  TEST_ASSERT_EQUAL_INT(0, fake_leds[APP_LED_LIVE]);
  TEST_ASSERT_EQUAL_INT(1, fake_btn_armed); /* після брязкоту ISR знову дозволено */
  TEST_ASSERT_EQUAL_UINT32(1, g_meas.btn_events);
  host_press(30); /* HOLD -> REC: стирання першого сектора, потім MODE,REC */
  host_ms(1500);  /* 1,5 с запису: ~75 семплів */
  TEST_ASSERT_NOT_NULL(strstr(fake_con_since(m), "MODE,REC"));
  TEST_ASSERT_EQUAL_INT(1, fake_leds[APP_LED_REC]);
  line_expect("status", "STATUS,mode=REC");
  line_expect("dump", "ERR,busy"); /* траєкторія пишеться */
  m = host_mark();
  host_press(30); /* REC -> PLAY */
  TEST_ASSERT_NOT_NULL(strstr(fake_con_since(m), "REC,DONE,session=1,samples="));
  TEST_ASSERT_NOT_NULL(strstr(fake_con_since(m), "MODE,PLAY"));
  host_ms(3000); /* відтворення закінчується: TRAJ_END -> HOLD */
  TEST_ASSERT_NOT_NULL(strstr(fake_con_since(m), "PLAY,DONE,session=1,samples="));
  TEST_ASSERT_NOT_NULL(strstr(fake_con_since(m), "MODE,HOLD"));
}

static void test_dump_and_erase(void)
{
  size_t m = host_mark();
  host_line("dump");
  host_ms(200);
  TEST_ASSERT_NOT_NULL(strstr(fake_con_since(m), "DUMP,0,"));
  TEST_ASSERT_NOT_NULL(strstr(fake_con_since(m), "DUMP,END,session=1,samples="));
  TEST_ASSERT_NOT_NULL(strstr(fake_con_since(m), "crc=OK"));
  m = host_mark();
  host_line("erase");
  host_line("erase"); /* друга довга операція — ERR,busy, як у ЛР4 */
  host_ms(200);
  TEST_ASSERT_NOT_NULL(strstr(fake_con_since(m), "ERR,busy"));
  TEST_ASSERT_NOT_NULL(strstr(fake_con_since(m), "ERASE,DONE,sectors=16"));
  line_expect("mode play", "ERR,no_trajectory"); /* усе стерто */
  host_ms(10);
  TEST_ASSERT_NOT_NULL(strstr(fake_con, "MODE,LIVE"));
}

static void test_mode_commands_and_short_rec(void)
{
  line_expect("mode rec", "MODE,REC");
  host_ms(500);
  line_expect("mode hold", "MODE,HOLD");
  host_ms(20);
  TEST_ASSERT_NOT_NULL(strstr(fake_con, "REC,DONE,session=1"));
  line_expect("mode play", "MODE,PLAY");
  host_ms(50);
  line_expect("mode live", "MODE,LIVE");
  host_ms(10);
  line_expect("evt", "name=mode");
}

/* Сценарій 6.2.8: «обрив живлення» на першій повній сторінці — записано лише 100 Б, МК перезапускається */
static void test_powerloss_tears_page(void)
{
  line_expect("fault powerloss", "FAULT,powerloss_armed");
  int resets = fake_resets;
  line_expect("mode rec", "MODE,REC");
  host_ms(2600); /* 122 семпли на сторінку по 20 мс — 2,44 с */
  TEST_ASSERT_EQUAL_INT(resets + 1, fake_resets);
  line_expect("mode live", "MODE,LIVE");
}

int main(void)
{
  UNITY_BEGIN();
  RUN_TEST(test_boot_sequence);
  RUN_TEST(test_status_and_simple_commands);
  RUN_TEST(test_reports);
  RUN_TEST(test_runtime_selftest_and_cal);
  RUN_TEST(test_button_cycles_modes);
  RUN_TEST(test_dump_and_erase);
  RUN_TEST(test_mode_commands_and_short_rec);
  RUN_TEST(test_powerloss_tears_page);
  return UNITY_END();
}
