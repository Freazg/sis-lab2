/**
 * @file    app_io.h
 * @brief   Форматування рядків без stdio і heap (ЛР3). У ЛР5 у UART пише лише Console (ao_print).
 */
#ifndef APP_IO_H
#define APP_IO_H

#include <stdarg.h>

#include <stddef.h>

#if defined(__GNUC__)
#define APP_PRINTF_FMT(a, b) __attribute__((format(printf, a, b)))
#else
#define APP_PRINTF_FMT(a, b)
#endif

/** Підмножина snprintf: %c %s %d %i %u %x %X, модифікатор l, ширина. Повертає потрібну довжину. */
int app_vformat(char *buf, size_t size, const char *fmt, va_list ap);
int app_format(char *buf, size_t size, const char *fmt, ...) APP_PRINTF_FMT(3, 4);

#endif /* APP_IO_H */
