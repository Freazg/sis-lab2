/**
 * @file    imath.h
 * @brief   Цілочислова математика без float (Cortex-M0+ не має FPU).
 */
#ifndef IMATH_H
#define IMATH_H

#include <stdint.h>

/** Ділення з округленням до найближчого (half away from zero). den > 0. */
/* Ділення зі знаком через беззнакове (den > 0): результат той самий, що в оператора / мови C (округлення до
 * нуля), але без знакових підпрограм libgcc __divsi3 і __divdi3 — ЛР5, флеш 32 КБ (docs/qp-design.md). */
static inline int32_t idiv32(int32_t num, uint32_t den)
{
  uint32_t q = (num < 0 ? 0u - (uint32_t)num : (uint32_t)num) / den;
  return num < 0 ? -(int32_t)q : (int32_t)q;
}

static inline int64_t idiv64(int64_t num, uint64_t den)
{
  uint64_t q = (num < 0 ? 0u - (uint64_t)num : (uint64_t)num) / den;
  return num < 0 ? -(int64_t)q : (int64_t)q;
}

static inline int32_t idiv_round(int32_t num, int32_t den)
{
  uint32_t d = (uint32_t)den;
  return (num >= 0) ? (int32_t)(((uint32_t)num + d / 2u) / d) : -(int32_t)(((0u - (uint32_t)num) + d / 2u) / d);
}

/** floor(sqrt(v)), побітовий метод — без ділень. */
uint32_t isqrt_u64(uint64_t v);

/**
 * atan2(y, x) у сотих частках градуса, діапазон (-18000, 18000].
 * Апроксимація atan(z) ≈ π/4·z + 0.273·z·(1−|z|) для |z| ≤ 1, похибка < 0.25°.
 */
int32_t iatan2_cdeg(int32_t y, int32_t x);

#endif /* IMATH_H */
