/**
 * @file    bsp.h
 * @brief   BSP ЛР5: єдиний файл App/, що бачить FreeRTOS (методичка §4.1 п. 9). Хуки ядра, переривання ->
 *          події QP (лише FromISR API), Q_onError, вимірювання ОС і QP (tasks, stack, heap, ctxsw, qstat).
 */
#ifndef BSP_H
#define BSP_H

#include <stddef.h>
#include <stdint.h>

#include "ao.h"

/** Після QActive_start(): ім'я, довжина черги і стек для STACK і QSTAT (методичка §8.4, BSP_traceAo). */
void bsp_ao_started(QActive *ao, uint16_t qlen, uint16_t stack_words);
/** Пули подій для QSTAT: кількість блоків кожного (номери з 1). */
void bsp_pools(uint16_t n1, uint16_t n2);

size_t bsp_os_report(int id, unsigned part, char *buf, size_t size);

/* З обробників переривань (Core/Src/stm32c0xx_it.c), у Wokwi — і з відкладеної частини під маскою */
void bsp_btn_from_isr(void);
void bsp_aux_from_isr(void);
void bsp_con_from_isr(void); /**< лише збірка APP_CON_ISR=1 */
void bsp_tick_cost(uint32_t cycles);
void bsp_hardfault(const uint32_t *frame); /**< тривалість обробника SysTick, такти (ЛР4 §6.5) */

#endif /* BSP_H */
