/* USER CODE BEGIN Header */
/**
  ******************************************************************************
  * @file    stm32c0xx_hal_msp.c
  * @brief   MSP: тактування периферії та alternate functions пінів.
  *          Номери пінів і AF беруться з Platform/board.h (єдине джерело).
  ******************************************************************************
  */
/* USER CODE END Header */
#include "main.h"

void HAL_MspInit(void)
{
  __HAL_RCC_SYSCFG_CLK_ENABLE();
  __HAL_RCC_PWR_CLK_ENABLE();
}

/* Піни периферії: AF, тип виходу, швидкість, підтяжка — ті самі значення, що були в af_pin (ЛР2–ЛР4) */
void HAL_UART_MspInit(UART_HandleTypeDef *huart)
{
  /* RX FT232RL без внутрішнього pull-up: FT232RL з VCCIO=5 В видає до 4.9 В, а DS13867 Table 24 note 2
     вимагає вимкнених pull-up/down при VIN > VDD+0.3 В */
  static const uint16_t con[] = { PIN_CFG(PORT_A, 2, PIN_AF, PIN_PP, 0, 0, 1), PIN_CFG(PORT_A, 3, PIN_AF, PIN_PP, 0, 0, 1) };
  static const uint16_t aux[] = { PIN_CFG(PORT_B, 6, PIN_AF, PIN_PP, 0, 0, 0), PIN_CFG(PORT_B, 7, PIN_AF, PIN_PP, 0, 0, 0) };
  if (huart->Instance == USART2)
  {
    __HAL_RCC_USART2_CLK_ENABLE();
    board_pins(con, BOARD_DIM(con));
  }
  else
  {
    __HAL_RCC_USART1_CLK_ENABLE();
    board_pins(aux, BOARD_DIM(aux));
  }
}

void HAL_I2C_MspInit(I2C_HandleTypeDef *hi2c)
{
  /* open-drain; зовнішні pull-up — на модулі GY-521, внутрішні вимкнені */
  static const uint16_t pins[] = { PIN_CFG(PORT_B, 8, PIN_AF, PIN_OD, 0, 0, 6), PIN_CFG(PORT_B, 9, PIN_AF, PIN_OD, 0, 0, 6) };
  (void)hi2c;
  board_pins(pins, BOARD_DIM(pins));
  __HAL_RCC_I2C1_CLK_ENABLE();
}

void HAL_SPI_MspInit(SPI_HandleTypeDef *hspi)
{
  static const uint16_t pins[] = { PIN_CFG(PORT_B, 3, PIN_AF, PIN_PP, 2, 0, 0), PIN_CFG(PORT_A, 6, PIN_AF, PIN_PP, 2, 0, 0),
                                   PIN_CFG(PORT_A, 7, PIN_AF, PIN_PP, 2, 0, 0) };
  (void)hspi;
  __HAL_RCC_SPI1_CLK_ENABLE();
  board_pins(pins, BOARD_DIM(pins));
}

void HAL_TIM_MspPostInit(TIM_HandleTypeDef *htim)
{
  static const uint16_t pins[] = { PIN_CFG(PORT_B, 4, PIN_AF, PIN_PP, 0, 0, 1), PIN_CFG(PORT_B, 5, PIN_AF, PIN_PP, 0, 0, 1) };
  (void)htim;
  board_pins(pins, BOARD_DIM(pins));
}
