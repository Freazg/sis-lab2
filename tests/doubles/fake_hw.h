/**
 * @file    fake_hw.h
 * @brief   Повний fake app_hw_t для тестів App/: fake I2C (MPU-6050), fake SPI-flash (W25Q64), fake ШІМ, LED,
 *          кнопка, консоль у буфер (передача «миттєва»: TX_DONE — після диспетчеризації, ao_host.c).
 */
#ifndef FAKE_HW_H
#define FAKE_HW_H

#include "ao.h"
#include "app_hw.h"
#include "fake_i2c.h"
#include "fake_spiflash.h"

typedef struct {
  app_hw_t hw;
  fake_i2c_t i2c_fake;
  i2c_bus_t i2c;
  fake_spiflash_t flash_fake;
  spi_bus_t spi;
  mpu6050_t mpu;
  w25q64_t flash;
  servo_t pan;
  servo_t tilt;
} fake_hw_t;

extern char fake_con[262144];
extern size_t fake_con_len;
extern char fake_aux[512];
extern int fake_con_tx_pending; /**< Console віддала буфер драйверу, TX_DONE ще не надіслано */
extern int fake_aux_tx_pending;
extern int fake_leds[APP_LED_COUNT];
extern int fake_led_stuck[APP_LED_COUNT]; /**< 1 — вивід не змінюється (обрив) */
extern int fake_button;
extern int fake_btn_armed;
extern int fake_mark_edges;
extern int fake_recovered;
extern uint32_t fake_cycles_extra;   /**< такти поверх fake_time_now_ms */
extern int fake_probe_edges[4];
extern int fake_resets;
extern uint32_t fake_rx_dropped;
extern int fake_os_reports;

/** Налаштувати стенд «усе справне»: MPU у спокої (1 g по Z, 24 °C), флеш відповідає EF4017. */
void fake_hw_init(fake_hw_t *f);

/** Скільки разів підрядок зустрічається у виводі консолі. */
int fake_con_count(const char *needle);
/** Вивід консолі після позиції mark (рядки, надруковані з того моменту). */
const char *fake_con_since(size_t mark);

#endif /* FAKE_HW_H */
