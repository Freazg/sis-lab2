/**
 * @file    platform.h
 * @brief   Адаптація до плати: реалізації інтерфейсів Devices/bus.h поверх HAL
 *          і функції GPIO/UART для прикладного шару.
 *          Platform/ може включати HAL і Devices/bus.h, але не App/.
 */
#ifndef PLATFORM_H
#define PLATFORM_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "bus.h"

extern const i2c_bus_t   platform_i2c1;
extern const spi_bus_t   platform_spi1_flash;
extern const pwm_out_t   platform_pwm_pan;
extern const pwm_out_t   platform_pwm_tilt;
extern const dev_time_t  platform_time; /**< HAL_Delay: лише до старту планувальника */
uint32_t platform_millis(void);

/** Індекс LED збігається з app_led_t (0 = LIVE, 1 = REC). */
void platform_led_set(int idx, bool on);
bool platform_led_get(int idx);
bool platform_button_pressed(void);
void platform_mark(bool level);

void platform_con_write(const char *s, size_t len);
int  platform_con_getc(void);
void platform_con_start_rx(void); /**< увімкнути переривання прийому USART2 */
bool platform_con_rx_isr(void);  /**< з USART2_IRQHandler; true — прийнято байт */
dev_status_t platform_aux_write(const char *s, size_t len);

/* Передача на перериваннях (ЛР5): кінець — platform_*_tx_take_done(); для консолі — з хука простою (bsp.c) */
void platform_con_tx_start(const char *s, size_t len);
void platform_con_tx_abort(void); /**< Q_onError: далі синхронний platform_con_write */
void platform_aux_tx_start(const char *s, size_t len);
bool platform_con_tx_isr(void);       /**< з USART2_IRQHandler: наступний байт; без викликів QP */
bool platform_con_tx_take_done(void); /**< true — буфер передано (один раз) */
bool platform_aux_tx_isr(void);  /**< з USART1_IRQHandler; true — передачу закінчено */
bool platform_aux_tx_take_done(void);
void platform_aux_start_irq(void);

void platform_i2c_init(void);  /**< тактування, піни і TIMINGR 400 кГц */
dev_status_t platform_i2c_mem_read_restart(uint8_t addr7, uint8_t reg, uint8_t *val);
void platform_i2c_recover(void);

uint32_t platform_sysclk_hz(void);

/** Викликається з TIM14_IRQHandler: база часу HAL (SysTick належить FreeRTOS). */
void platform_tick_isr(void);

/* ---- Вимірювання (ЛР3) --------------------------------------------------- */
/**
 * Лічильник тактів ядра 32 біт. На Cortex-M0+ немає DWT CYCCNT (ARMv6-M), тому значення
 * складається з uwTick і поточного TIM14->CNT. Семантика та сама, що в CYCCNT: беззнакова
 * різниця коректна для інтервалів до 2^32 тактів (89,5 с при 48 МГц).
 */
uint32_t platform_cycles(void);
uint32_t platform_cal_loop(void);  /**< такти на 500 ітерацій еталонного циклу */
uint32_t platform_micros(void);    /**< час від скидання, мкс (32 біти, ≈ 71 хв до переповнення) */
void platform_probe(unsigned n, bool level);
void platform_trace_prio(unsigned prio); /**< PB12..PB14: пріоритет поточної задачі (ЛР5 §8.2) */

/** Викликається з EXTI4_15_IRQHandler: мітка часу першого спаду B1 до обробки. */
bool platform_btn_isr(void); /**< true — нова подія; спади брязкоту до її обробки — false */
/** Забрати подію кнопки. Повертає true і мітку часу, якщо вона була. */
bool platform_btn_take(uint32_t *t_cycles);
bool platform_btn_peek(uint32_t *t_cycles); /**< мітка без скидання: спади брязкоту далі ігноруються */
void platform_btn_arm(void);                /**< дозволити наступну подію (Controller після брязкоту) */

/** Забрати мітку часу прийому кінця рядка ('\n') з черги ISR. */
bool platform_rx_eol_take(uint32_t *t_cycles);
uint32_t platform_rx_dropped(void); /**< байтів втрачено: ринг + апаратний ORE */

void platform_stack_paint(void);    /**< викликати першим рядком main() */
uint32_t platform_stack_used(void);
uint32_t platform_stack_size(void);
void platform_reset(void);

#endif /* PLATFORM_H */
