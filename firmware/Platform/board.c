/**
 * @file    board.c
 * @brief   Визначення хендлів периферії (оголошені в board.h).
 */
#include "board.h"

UART_HandleTypeDef huart1;
UART_HandleTypeDef huart2;
I2C_HandleTypeDef  hi2c1;
SPI_HandleTypeDef  hspi1;
TIM_HandleTypeDef  htim3;

void board_pins(const uint16_t *cfg, unsigned n)
{
  while (n-- != 0u) {
    uint32_t c = *cfg++;
    GPIO_TypeDef *p = (GPIO_TypeDef *)(GPIOA_BASE + (c >> 14) * (GPIOB_BASE - GPIOA_BASE));
    uint32_t pin = (c >> 10) & 15u;
    uint32_t sh2 = pin * 2u;
    uint32_t sh4 = (pin & 7u) * 4u;
    /* AFR — до MODER, як у HAL_GPIO_Init: вивід не опиняється на чужій альтернативній функції */
    p->AFR[pin >> 3] = (p->AFR[pin >> 3] & ~(15u << sh4)) | ((c & 7u) << sh4);
    p->OSPEEDR = (p->OSPEEDR & ~(3u << sh2)) | (((c >> 5) & 3u) << sh2);
    p->OTYPER = (p->OTYPER & ~(1u << pin)) | (((c >> 7) & 1u) << pin);
    p->PUPDR = (p->PUPDR & ~(3u << sh2)) | (((c >> 3) & 3u) << sh2);
    p->MODER = (p->MODER & ~(3u << sh2)) | (((c >> 8) & 3u) << sh2);
  }
}
