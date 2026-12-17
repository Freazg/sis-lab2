/**
  ******************************************************************************
  * @file    stm32c0xx_it.c
  * @brief   Обробники переривань Cortex-M0+.
  ******************************************************************************
  */
#include "main.h"
#include "stm32c0xx_it.h"

void NMI_Handler(void)
{
  while (1)
  {
  }
}

void HardFault_Handler(void)
{
  while (1)
  {
  }
}

void SVC_Handler(void)
{
}

void PendSV_Handler(void)
{
}

/** SysTick 1 kHz — база часу HAL (HAL_GetTick / HAL_Delay). */
void SysTick_Handler(void)
{
  HAL_IncTick();
}

/** I2C1: події та помилки на одній лінії (RM0490, таблиця векторів). */
void I2C1_IRQHandler(void)
{
  /* Як у коді, згенерованому CubeMX 6.19: помилка або подія. */
  if ((hi2c1.Instance->ISR & (I2C_FLAG_BERR | I2C_FLAG_ARLO | I2C_FLAG_OVR)) != 0U)
  {
    HAL_I2C_ER_IRQHandler(&hi2c1);
  }
  else
  {
    HAL_I2C_EV_IRQHandler(&hi2c1);
  }
}
