/**
 * @file    libc_min.c
 * @brief   memcpy, memset і __udivmoddi4 замість версій newlib-nano і libgcc (ЛР5): ті самі функції за стандартом C, але побайтові
 *          цикли займають ~40 Б флеш замість ~330 Б. Найбільший блок, який копіюється чи заповнюється, —
 *          сторінка траєкторії 256 Б (memset у traj_enc_begin), тож різниця в швидкості не помітна.
 *          Оптимізація, що перетворює цикл назад на виклик memcpy/memset, тут вимкнена.
 */
#include <stddef.h>
#include <stdint.h>

__attribute__((optimize("no-tree-loop-distribute-patterns"))) void *memcpy(void *dst, const void *src, size_t n)
{
  unsigned char *d = dst;
  const unsigned char *s = src;
  while (n-- != 0u) {
    *d++ = *s++;
  }
  return dst;
}

__attribute__((optimize("no-tree-loop-distribute-patterns"))) void *memset(void *dst, int c, size_t n)
{
  unsigned char *d = dst;
  while (n-- != 0u) {
    *d++ = (unsigned char)c;
  }
  return dst;
}

/*
 * Беззнакове ділення 64/64 для __aeabi_uldivmod (libgcc викликає саме цю функцію). Версія libgcc для ARMv6-M —
 * 406 Б; тут — швидка гілка через 32-бітне ділення (у прошивці це майже всі випадки: dt, середні, відсотки)
 * і порозрядне ділення від старшого ненульового біта для решти. Результат той самий: частка й остача за
 * визначенням єдині.
 */
__attribute__((used)) uint64_t __udivmoddi4(uint64_t n, uint64_t d, uint64_t *rem)
{
  if ((n >> 32) == 0u && (d >> 32) == 0u) {
    uint32_t q32 = (uint32_t)n / (uint32_t)d;
    if (rem != NULL) {
      *rem = (uint32_t)n - q32 * (uint32_t)d;
    }
    return q32;
  }
  uint64_t q = 0;
  uint64_t r = 0;
  unsigned bits = 64;
  while (bits != 0u && (n >> 63) == 0u) { /* старші нульові біти не дають розрядів частки */
    n <<= 1;
    bits--;
  }
  while (bits-- != 0u) {
    r = (r << 1) | (n >> 63);
    n <<= 1;
    q <<= 1;
    if (r >= d) {
      r -= d;
      q |= 1u;
    }
  }
  if (rem != NULL) {
    *rem = r;
  }
  return q;
}

__attribute__((optimize("no-tree-loop-distribute-patterns"))) size_t strlen(const char *s)
{
  const char *p = s;
  while (*p != '\0') {
    p++;
  }
  return (size_t)(p - s);
}

/*
 * Прошивка написана на C: статичних конструкторів (C++) немає, .init_array порожній. Тому старт C-бібліотеки
 * (crtbegin, _init, __libc_init_array — ~250 Б) замінено порожньою функцією, яку кличе startup_stm32c031xx.s,
 * а збірка лінкується з -nostartfiles (firmware/Makefile).
 */
void __libc_init_array(void) {}
