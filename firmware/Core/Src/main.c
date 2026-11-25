/* USER CODE BEGIN Header */
/**
  ******************************************************************************
  * @file    main.c
  * @brief   Точка входу. Структура файлу — як у STM32CubeMX: ініціалізація
  *          периферії у функціях MX_*_Init(), власний код лише між маркерами
  *          USER CODE BEGIN/END, щоб повторна генерація з .ioc його не стерла.
  *
  *          main.c — composition root: збирає app_hw_t з об'єктів Platform/ і драйверів Devices/,
  *          створює пули подій і п'ять активних об'єктів QP/C, запускає QF_run() (FreeRTOS, ЛР5 §7.4).
  ******************************************************************************
  */
/* USER CODE END Header */
#include "main.h"

/* USER CODE BEGIN Includes */
#include "FreeRTOS.h"
#include "ao.h"
#include "bsp.h"
#include "meas.h"
#include "platform.h"
/* USER CODE END Includes */

/* USER CODE BEGIN PV */
static mpu6050_t mpu;
static w25q64_t flash;
static servo_t servo_pan;
static servo_t servo_tilt;
/* Час для драйверів: мілісекунди HAL (TIM14). Затримки немає: AO чекають часовими подіями (ЛР5 §4.1 п. 2),
 * тож драйвер, якому знадобилась би затримка (mpu6050_init), її пропускає */
static const dev_time_t ao_time = { platform_millis, NULL };
static void led_set(app_led_t led, bool on);
static bool led_get(app_led_t led);
/* Статичний ініціалізатор, а не присвоєння в main(): менше коду (ЛР4, флеш під ядро ОС) */
static app_hw_t hw = {
    .i2c = &platform_i2c1,
    .spi = &platform_spi1_flash,
    .time = &ao_time,
    .mpu = &mpu,
    .flash = &flash,
    .servo_pan = &servo_pan,
    .servo_tilt = &servo_tilt,
    .led_set = led_set,
    .led_get = led_get,
    .button_pressed = platform_button_pressed,
    .mark = platform_mark,
    .con_tx_start = platform_con_tx_start,
    .aux_tx_start = platform_aux_tx_start,
    .btn_arm = platform_btn_arm,
    .i2c_mem_read_restart = platform_i2c_mem_read_restart,
    .i2c_recover = platform_i2c_recover,
    .cycles = platform_cycles,
    .micros = platform_micros,
    .cal_loop = platform_cal_loop,
    .probe = platform_probe,
    .rx_dropped = platform_rx_dropped,
    .stack_used = platform_stack_used,
    .stack_size = platform_stack_size,
    .reset = platform_reset,
    .os_report = bsp_os_report,
    .board_name = BOARD_NAME,
    .fw_version = FW_VERSION,
    .fw_git = FW_GIT_HASH,
};

/* ---- Пам'ять QP: усе статичне (§5.10). Розміри — за QSTAT і STACK після S3 (docs/qp-design.md) ---- */
#if APP_SCN == SCN_POOL1
#define POOL_SMALL_N 1 /* §9.3.5: вичерпання пулу */
#endif
#if APP_SCN == SCN_STACK_SMALL
#define SENSOR_STACK_WORDS 112 /* §9.2: нижче виміряних 127 слів (STACK після dump: free_min_words=33 з 160) */
#endif
#ifndef SENSOR_STACK_WORDS
#define SENSOR_STACK_WORDS 160
#endif
#ifndef POOL_SMALL_N
#define POOL_SMALL_N 20 /* ≤ 32 Б: команди, режими, відліки, семпли, запити флеш, ланцюжки */
#endif
#ifndef POOL_TEXT_N
#define POOL_TEXT_N 7   /* TextEvt і LineEvt */
#endif
static QF_MPOOL_EL(StatusEvt) smallSto[POOL_SMALL_N];
static QF_MPOOL_EL(TextEvt) textSto[POOL_TEXT_N];

typedef struct {
  QActive *const *ao; /* адреса вказівника AO_x: константа ініціалізації */
  uint8_t prio;
  const char *name;
  QEvtPtr *qsto;
  uint16_t qlen;
  StackType_t *stk;
  uint16_t stk_words;
} ao_cfg_t;

#define AO_MEM(n_, q_, s_) static QEvtPtr n_##Q[q_]; static StackType_t n_##Stk[s_]
AO_MEM(traj, 12, 160);
AO_MEM(console, 16, 192);
AO_MEM(servo, 12, 128);
AO_MEM(sensor, 6, SENSOR_STACK_WORDS);
AO_MEM(ctrl, 8, 128);
#define AO_CFG(ao_, p_, name_, n_) { &ao_, p_, name_, n_##Q, Q_DIM(n_##Q), n_##Stk, Q_DIM(n_##Stk) }
/* Console — останнім: її початковий перехід (банер, самотест) надсилає події Sensor */
static const ao_cfg_t ao_cfg[] = {
    AO_CFG(AO_Traj, PRIO_TRAJ, "Traj", traj),
    AO_CFG(AO_Servo, PRIO_SERVO, "Servo", servo),
    AO_CFG(AO_Sensor, PRIO_SENSOR, "Sensor", sensor),
    AO_CFG(AO_Controller, PRIO_CONTROLLER, "Ctrl", ctrl),
    AO_CFG(AO_Console, PRIO_CONSOLE, "Console", console),
};
/* USER CODE END PV */

static void SystemClock_Config(void);
static void MX_GPIO_Init(void);
static void MX_USART2_UART_Init(void);
static void MX_USART1_UART_Init(void);
static void MX_I2C1_Init(void);
static void MX_SPI1_Init(void);
static void MX_TIM3_Init(void);

/* USER CODE BEGIN 0 */
static void led_set(app_led_t led, bool on) { platform_led_set((int)led, on); }
static bool led_get(app_led_t led) { return platform_led_get((int)led); }
/* USER CODE END 0 */

int main(void)
{
  /* USER CODE BEGIN 1 */
  platform_stack_paint();
  /* USER CODE END 1 */
  HAL_Init();
  SystemClock_Config();

  MX_GPIO_Init();
  MX_USART2_UART_Init();
  MX_USART1_UART_Init();
  MX_I2C1_Init();
  MX_SPI1_Init();
  MX_TIM3_Init();

  /* USER CODE BEGIN 2 */
  servo_init(&servo_pan, &platform_pwm_pan, SERVO_DEFAULT_MIN_US, SERVO_DEFAULT_MAX_US);
  servo_init(&servo_tilt, &platform_pwm_tilt, SERVO_DEFAULT_MIN_US, SERVO_DEFAULT_MAX_US);

  hw.sysclk_hz = platform_sysclk_hz(); /* після SystemClock_Config */
  hw.tick_us = 1000000u / configTICK_RATE_HZ;
  g_tick_us = hw.tick_us;
  meas_init(hw.sysclk_hz / 1000000u, APP_IMU_PERIOD_US);

  QF_init(); /* замість створення задач, черг і м'ютексів ЛР4 (§7.5 п. 4) */
  QF_poolInit(smallSto, sizeof smallSto, sizeof smallSto[0]); /* пули — за зростанням розміру блоку */
  QF_poolInit(textSto, sizeof textSto, sizeof textSto[0]);
  bsp_pools(POOL_SMALL_N, POOL_TEXT_N);

  Traj_ctor(&hw);
  Servo_ctor(&hw);
  Sensor_ctor(&hw);
  Controller_ctor(&hw);
  Console_ctor(&hw);
  for (unsigned i = 0; i < Q_DIM(ao_cfg); i++)
  {
    const ao_cfg_t *c = &ao_cfg[i];
    QActive_setAttr(*c->ao, TASK_NAME_ATTR, c->name);
    QActive_start(*c->ao, c->prio, c->qsto, c->qlen, c->stk, c->stk_words * sizeof(StackType_t), NULL);
    bsp_ao_started(*c->ao, c->qlen, c->stk_words);
  }
  (void)QF_run(); /* QF_onStartup(), vTaskStartScheduler(); не повертається */
  /* USER CODE END 2 */

  while (1)
  {
  }
}

/*
 * Ініціалізація тактування, UART, SPI і TIM3 — на регістрах (ЛР4). Значення ті самі, що давали
 * HAL_RCC_*Config, HAL_UART_Init, HAL_SPI_Init і HAL_TIM_PWM_*. Обмін по SPI і I2C — теж на регістрах
 * (Platform/platform.c): сигнали на шинах ті самі, змінилась лише кількість інструкцій між байтами. Звільнило флеш під ядро FreeRTOS (docs/metrics/memory.md).
 */

/** HSI48 /1 -> SYSCLK 48 МГц, AHB /1, APB /1. 1 wait state (RM0490 Table 14 p.59). */
static void SystemClock_Config(void)
{
  FLASH->ACR = (FLASH->ACR & ~FLASH_ACR_LATENCY) | FLASH_ACR_LATENCY_0; /* спершу затримка флеш */
  while ((FLASH->ACR & FLASH_ACR_LATENCY) != FLASH_ACR_LATENCY_0)
  {
  }
  RCC->CR &= ~RCC_CR_HSIDIV; /* HSIDIV = 1; після скидання 4 -> 12 МГц */
  RCC->CFGR &= ~(RCC_CFGR_SW | RCC_CFGR_HPRE | RCC_CFGR_PPRE); /* SYSCLK = HSISYS, AHB /1, APB /1 */
  SystemCoreClockUpdate();
  if (HAL_InitTick(TICK_INT_PRIORITY) != HAL_OK)
  {
    Error_Handler();
  }
}

/** 8N1, oversampling 16, FIFO вимкнено — як HAL_UART_Init з полями CubeMX. */
static void uart_init_common(UART_HandleTypeDef *h, USART_TypeDef *inst, uint32_t baud)
{
  h->Instance = inst;
  HAL_UART_MspInit(h); /* тактування і піни */
  inst->CR1 = 0;
  inst->CR2 = 0;
  inst->CR3 = 0;
  inst->PRESC = 0;
  inst->BRR = (BOARD_PCLK_HZ + baud / 2u) / baud; /* 48e6/115200 -> 417, як UART_DIV_SAMPLING16 */
  inst->CR1 = USART_CR1_TE | USART_CR1_RE | USART_CR1_UE;
}

static void MX_USART2_UART_Init(void)
{
  uart_init_common(&huart2, USART2, CON_BAUD);
}

static void MX_USART1_UART_Init(void)
{
  uart_init_common(&huart1, USART1, AUX_BAUD);
}

static void MX_I2C1_Init(void)
{
  platform_i2c_init(); /* Fast-mode 400 кГц, TIMINGR з RM0490 Table 115 (Platform/board.h) */
}

static void MX_SPI1_Init(void)
{
  hspi1.Instance = SPI1;
  hspi1.Init.Mode = SPI_MODE_MASTER;
  hspi1.Init.Direction = SPI_DIRECTION_2LINES;
  hspi1.Init.DataSize = SPI_DATASIZE_8BIT;
  hspi1.Init.CLKPolarity = SPI_POLARITY_LOW;   /* mode 0: CPOL=0 */
  hspi1.Init.CLKPhase = SPI_PHASE_1EDGE;       /*         CPHA=0 */
  hspi1.Init.NSS = SPI_NSS_SOFT;               /* CS# — GPIO PB0 */
  hspi1.Init.BaudRatePrescaler = SPI_PRESCALER;
  hspi1.Init.FirstBit = SPI_FIRSTBIT_MSB;
  hspi1.Init.TIMode = SPI_TIMODE_DISABLE;
  hspi1.Init.CRCCalculation = SPI_CRCCALCULATION_DISABLE;
  hspi1.Init.CRCPolynomial = 7;
  hspi1.Init.CRCLength = SPI_CRC_LENGTH_DATASIZE;
  hspi1.Init.NSSPMode = SPI_NSS_PULSE_DISABLE;
  HAL_SPI_MspInit(&hspi1);
  /* Ті самі біти, що пише HAL_SPI_Init (RM0490 §26.7): майстер, NSS програмний, 8 біт, FRXTH для 8 біт */
  SPI1->CR1 = SPI_CR1_MSTR | SPI_PRESCALER | SPI_CR1_SSM | SPI_CR1_SSI;
  SPI1->CR2 = SPI_DATASIZE_8BIT | SPI_CR2_FRXTH;
  /* обмін — на регістрах, Platform/platform.c spi_transfer() */
}

/** TIM3: 1 тік = 1 мкс, період 20 мс, PWM1 на CH1/CH2 із попереднім завантаженням CCR і ARR. */
static void MX_TIM3_Init(void)
{
  htim3.Instance = TIM3;
  __HAL_RCC_TIM3_CLK_ENABLE();
  TIM3->PSC = SERVO_TIM_PSC;
  TIM3->ARR = SERVO_TIM_ARR;
  TIM3->CCMR1 = (6u << TIM_CCMR1_OC1M_Pos) | TIM_CCMR1_OC1PE | (6u << TIM_CCMR1_OC2M_Pos) | TIM_CCMR1_OC2PE;
  TIM3->CCR1 = 1472; /* 90° для діапазону 544..2400 мкс */
  TIM3->CCR2 = 1472;
  TIM3->CCER = TIM_CCER_CC1E | TIM_CCER_CC2E;
  TIM3->CR1 = TIM_CR1_ARPE;
  TIM3->EGR = TIM_EGR_UG;
  HAL_TIM_MspPostInit(&htim3); /* піни ШІМ — після конфігурації каналів, щоб серво не смикались */
  TIM3->CR1 |= TIM_CR1_CEN;
}

static void MX_GPIO_Init(void)
{
  /* Виходи: CS# флеш (high speed), LED (low), MARK і PROBE0..3 (high); вхід B1 з pull-up, як у BSP ST */
  static const uint16_t pins[] = {
    PIN_CFG(PORT_B, 0, PIN_OUT, PIN_PP, 2, 0, 0),  /* FLASH_CS  PB0 */
    PIN_CFG(PORT_A, 15, PIN_OUT, PIN_PP, 0, 0, 0), /* LED_LIVE  PA15 */
    PIN_CFG(PORT_B, 10, PIN_OUT, PIN_PP, 0, 0, 0), /* LED_REC   PB10 */
    PIN_CFG(PORT_A, 9, PIN_OUT, PIN_PP, 2, 0, 0),  /* MARK      PA9 */
    PIN_CFG(PORT_A, 0, PIN_OUT, PIN_PP, 2, 0, 0),  /* PROBE0    PA0 */
    PIN_CFG(PORT_A, 1, PIN_OUT, PIN_PP, 2, 0, 0),  /* PROBE1    PA1 */
    PIN_CFG(PORT_A, 4, PIN_OUT, PIN_PP, 2, 0, 0),  /* PROBE2    PA4 */
    PIN_CFG(PORT_B, 1, PIN_OUT, PIN_PP, 2, 0, 0),  /* PROBE3    PB1 */
    PIN_CFG(PORT_B, 12, PIN_OUT, PIN_PP, 2, 0, 0), /* PRIO0..2  PB12..PB14: пріоритет поточної задачі (§8.2) */
    PIN_CFG(PORT_B, 13, PIN_OUT, PIN_PP, 2, 0, 0),
    PIN_CFG(PORT_B, 14, PIN_OUT, PIN_PP, 2, 0, 0),
    PIN_CFG(PORT_C, 13, PIN_IN, PIN_PP, 0, 1, 0),  /* B1        PC13, pull-up */
  };
  RCC->IOPENR |= RCC_IOPENR_GPIOAEN | RCC_IOPENR_GPIOBEN | RCC_IOPENR_GPIOCEN;
  FLASH_CS_PORT->BSRR = FLASH_CS_PIN; /* CS# неактивний до першого обміну; LED, MARK, PROBE — 0 після скидання */
  board_pins(pins, Q_DIM(pins));
  /* EXTI13: спад (B1 натиснута = низький рівень), лінія PC13 (RM0490 §14.5.8) */
  EXTI->EXTICR[3] = (EXTI->EXTICR[3] & ~(0xFFu << 8)) | (2u << 8);
  EXTI->FTSR1 |= BTN_PIN;
  EXTI->IMR1 |= BTN_PIN;
  HAL_NVIC_SetPriority(BTN_EXTI_IRQn, BTN_EXTI_PRIO, 0);
  HAL_NVIC_EnableIRQ(BTN_EXTI_IRQn);
}

void Error_Handler(void)
{
  /* USER CODE BEGIN Error_Handler_Debug */
  __disable_irq();
  while (1)
  {
  }
  /* USER CODE END Error_Handler_Debug */
}

#ifdef USE_FULL_ASSERT
void assert_failed(uint8_t *file, uint32_t line)
{
  (void)file;
  (void)line;
}
#endif
