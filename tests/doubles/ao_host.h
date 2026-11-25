/**
 * @file    ao_host.h
 * @brief   Сеанс прошивки ЛР5 на хості: старт п'яти AO як у main.c, рядки команд, кнопка B1, тіки FreeRTOS.
 *          Події з «переривань» (LINE, BUTTON, TX_DONE, AUX_DONE) надсилає обв'язка; передача UART миттєва.
 */
#ifndef AO_HOST_H
#define AO_HOST_H

#include <stddef.h>
#include <stdint.h>

#include "fake_hw.h"

extern fake_hw_t g_fake;

/** fake_hw_init, QF_init, пули, AO і старт до READY (самотест, TRAJ, MODE,LIVE). */
void host_boot(void);
/** Якщо задано — викликається після fake_hw_init, до старту AO (стенд із несправністю). */
extern void (*host_before_start)(fake_hw_t *f);
/** Диспетчеризувати все, що в чергах, разом із TX_DONE/AUX_DONE від «драйвера». */
void host_run(void);
/** n тіків по 1 мс: часові події QP і fake_time. */
void host_ms(uint32_t n);
/** Рядок команди, як від ISR USART2 (LineEvt), з міткою '\n'. */
void host_line(const char *s);
/** Натискання B1 (BUTTON від EXTI) з утриманням hold_ms і відпусканням. */
void host_press(uint32_t hold_ms);
/** Позиція в fake_con: що надруковано після неї — fake_con_since(). */
size_t host_mark(void);
/** Виконати fn і повернути true, якщо в ній спрацював Q_onError (модуль у host_err_module). */
int host_expect_error(void (*fn)(void));

#endif /* AO_HOST_H */
