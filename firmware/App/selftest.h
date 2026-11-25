/**
 * @file    selftest.h
 * @brief   Самоперевірка пристроїв PRD (ЛР2), у ЛР5 розкладена між AO-власниками ресурсів: кожен
 *          перевіряє лише свої пристрої і передає StEvt далі ланцюжком
 *          Console (MCU) -> Sensor (MPU6050) -> Traj (W25Q64) -> Servo -> Controller (LED, B1) -> Console (FT232RL).
 *          Формат рядків ST,dev=…,res=… — той самий, що в ЛР2–ЛР4.
 */
#ifndef SELFTEST_H
#define SELFTEST_H

#include <stdbool.h>
#include <stdint.h>

#include "ao.h"

/* Пороги правдоподібності (обґрунтування — у docs/pinout.md §5 і docs/lab2-report.md). */
#define ST_ACCEL_NORM_MG       1000
#define ST_ACCEL_TOL_MG        110   /* ±3 % чутливості + ±80 mg zero-g по Z, [PS] §6.2 p.13 */
#define ST_GYRO_MAX_MDPS       20000 /* initial ZRO tolerance ±20 °/с, [PS] §6.1 p.12 */
#define ST_TEMP_MIN_CDEG       500   /* «кімнатна» температура стенда: 5..45 °C */
#define ST_TEMP_MAX_CDEG       4500

#define ST_FLASH_TEST_ADDR     0x7FF000u /* останній сектор 4 KB: не перетинається з даними журналу */
#define ST_FLASH_TEST_LEN      32u

#define ST_PULSE_TOL_US        2u        /* 1 тік TIM3 = 1 мкс; округлення */

/** Рядок ST,dev=<dev>,res=PASS|FAIL,<деталі> у TextEvt для Console; рахує pass/fail у r. */
void st_verdict(QActive *me, StEvt *r, const char *dev, bool ok, const char *fmt, ...)
    __attribute__((format(printf, 5, 6)));

void st_check_mcu(QActive *me, const app_hw_t *hw, StEvt *r);
/** MPU-6050, частина 1: WHO_AM_I і скидання. false — FAIL уже надруковано, чекати не треба. */
bool st_mpu_begin(QActive *me, const app_hw_t *hw, StEvt *r);
/** Частина 2, через MPU6050_STARTUP_MS після скидання: конфігурація, читання, пороги. */
void st_mpu_finish(QActive *me, const app_hw_t *hw, StEvt *r);
void st_check_servo(QActive *me, const app_hw_t *hw, StEvt *r, const char *pwm_name, servo_t *s);
void st_check_leds(QActive *me, const app_hw_t *hw, StEvt *r);
void st_check_button(QActive *me, const app_hw_t *hw, StEvt *r);

void selftest_flash_pattern(uint8_t *buf, uint32_t len, uint8_t seed);

#endif /* SELFTEST_H */
