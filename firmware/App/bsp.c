/**
 * @file    bsp.c
 * @brief   BSP ЛР5 (методичка §7.5 п. 5, зразок — bsp.c прикладу dpp_nucleo-c031c6): хуки FreeRTOS, переривання
 *          -> події QP, Q_onError, метрики ОС і QP. Єдиний файл App/, де дозволено API FreeRTOS (§4.1 п. 9).
 */
#include "bsp.h"

#include <stdarg.h>

#include "FreeRTOS.h"
#include "app_io.h"
#include "cli.h"
#include "meas.h"
#include "platform.h"
#include "queue.h"
#include "task.h"

/* ---- Реєстр AO: черги, стеки, імена (BSP_traceAo методички §8.4) ---------------------------- */
typedef struct {
  QActive *ao;
  const char *name;
  uint16_t qlen, stack_words;
  uint8_t qmax; /* найбільше подій у черзі в момент, коли задача AO її забирає */
} ao_info_t;

static ao_info_t l_ao[QF_MAX_ACTIVE + 1U];
static uint16_t l_pool[QF_MAX_EPOOL];

void bsp_ao_started(QActive *ao, uint16_t qlen, uint16_t stack_words)
{
  ao_info_t *i = &l_ao[ao->prio];
  i->ao = ao;
  i->name = pcTaskGetName(ao->thread);
  i->qlen = qlen;
  i->stack_words = stack_words;
}

void bsp_pools(uint16_t n1, uint16_t n2)
{
  l_pool[0] = n1;
  l_pool[1] = n2;
}

static size_t line(char *buf, size_t size, const char *fmt, ...) __attribute__((format(printf, 3, 4), unused));
static size_t line(char *buf, size_t size, const char *fmt, ...)
{
  va_list ap;
  va_start(ap, fmt);
  int n = app_vformat(buf, size, fmt, ap);
  va_end(ap);
  return (size_t)n < size ? (size_t)n : size - 1u;
}

/* ---- Сценарії §9.2–9.3 (App/scenario.h): те, що AO роблять навмисно всупереч §4.1 -------------- */
#if APP_SCN
#include "semphr.h"

void bsp_scn_delay(uint32_t ms)
{
  uint32_t t = ms * configTICK_RATE_HZ / 1000u;
  vTaskDelay(t != 0u ? t : 1u);
}

void bsp_scn_busy(uint32_t us)
{
  uint32_t t0 = platform_micros();
  while (platform_micros() - t0 < us) {
  }
}
#endif

#if APP_SCN == SCN_FAULTS
/** Інверсія з AO-власником (§5.8): ceiling — власник вище за клієнтів, як вимагає §5.8; інакше — його пріоритет. */
void bsp_scn_prio(void *ao, unsigned prio) { vTaskPrioritySet(((QActive *)ao)->thread, prio); }
#endif

#if APP_SCN == SCN_MUTEX
/* §9.3.1: ресурси під блокуванням, як у ЛР4. BUS — спільна «шина» Sensor (I2C) і Traj (запис у флеш): у методичці
 * сенсор і флеш на одній шині, у стенді — на різних, тож спільність задає один м'ютекс на обидві */
static StaticSemaphore_t scn_sto[3];
static SemaphoreHandle_t scn_res[3];
static uint32_t bus_n, bus_timeouts, bus_wait_max_us;

static void scn_create(void)
{
  scn_res[SCN_RES_MUTEX] = xSemaphoreCreateMutexStatic(&scn_sto[SCN_RES_MUTEX]);
  scn_res[SCN_RES_SEM] = xSemaphoreCreateBinaryStatic(&scn_sto[SCN_RES_SEM]);
  (void)xSemaphoreGive(scn_res[SCN_RES_SEM]);
  scn_res[SCN_RES_BUS] = xSemaphoreCreateMutexStatic(&scn_sto[SCN_RES_BUS]);
}

/** ms == UINT32_MAX — без обмеження. Очікування з обмеженням (Sensor) міряється: найдовше і скільки не дочекались. */
bool bsp_scn_take(unsigned res, uint32_t ms)
{
  uint32_t t0 = platform_micros();
  TickType_t t = ms == UINT32_MAX ? portMAX_DELAY : (TickType_t)(ms * configTICK_RATE_HZ / 1000u);
  bool ok = xSemaphoreTake(scn_res[res], t) == pdTRUE;
  if (ms != UINT32_MAX) {
    uint32_t w = platform_micros() - t0;
    bus_n++;
    bus_timeouts += !ok;
    if (w > bus_wait_max_us) {
      bus_wait_max_us = w;
    }
  }
  return ok;
}

void bsp_scn_give(unsigned res) { (void)xSemaphoreGive(scn_res[res]); }
#endif

#if APP_SCN == SCN_FAULTS || APP_SCN == SCN_QFLOOD_NOMARG
/* §9.3.4: пачка з SCN_QFLOOD_N подій з переривання тіку («генератор»), швидша за споживача — Servo, черга 12 */
static QEvt const floodEvt = QEVT_INITIALIZER(PING_SIG); /* Servo її ігнорує */
static volatile uint8_t qflood_armed;
static uint8_t qflood_sent, qflood_lost;

static void qflood_from_isr(BaseType_t *woken)
{
  qflood_armed = 0;
  for (unsigned i = 0; i < SCN_QFLOOD_N; i++) {
#if APP_SCN == SCN_QFLOOD_NOMARG
    QACTIVE_POST_FROM_ISR(AO_Servo, &floodEvt, woken, NULL); /* без запасу: переповнення -> Q_onError */
    qflood_sent++;
#else
    if (QACTIVE_POST_X_FROM_ISR(AO_Servo, &floodEvt, 1U, woken, NULL)) { /* запас 1: втрата з лічильником */
      qflood_sent++;
    } else {
      qflood_lost++;
    }
#endif
  }
}

static size_t report_qflood(unsigned part, char *buf, size_t size)
{
  if (part == 0u) {
    qflood_sent = 0;
    qflood_lost = 0;
    qflood_armed = 1; /* пачка піде з найближчого тіку, поки цей рядок передається */
    return line(buf, size, "QFLOOD,armed,to=Servo,n=%u,from=tick_isr\r\n", SCN_QFLOOD_N);
  }
  if (part == 1u) {
    return line(buf, size, "QFLOOD,api=%s,depth=%u,sent=%u,lost=%u,servo_qmax=%u\r\n",
                APP_SCN == SCN_QFLOOD_NOMARG ? "post_from_isr" : "post_x_from_isr,margin=1",
                (unsigned)l_ao[PRIO_SERVO].qlen, qflood_sent, qflood_lost, (unsigned)l_ao[PRIO_SERVO].qmax);
  }
  return 0;
}
#endif

/** traceQUEUE_RECEIVE (FreeRTOSConfig.h): waiting — разом із подією, яку зараз заберуть. */
void bsp_trace_queue_rx(const void *q, unsigned waiting)
{
  for (unsigned p = 1U; p <= QF_MAX_ACTIVE; ++p) {
    if (l_ao[p].ao != NULL && (const void *)l_ao[p].ao->eQueue == q) {
      if (waiting > l_ao[p].qmax) {
        l_ao[p].qmax = (uint8_t)waiting;
      }
      break;
    }
  }
}

/* ---- Хронологія і завантаження CPU (як ЛР4: час idle між перемиканнями) ---------------------- */
static uint32_t idle_acc_us, idle_since_us;
static volatile uint32_t switches;
static uint8_t cur_prio;
static perf_stat_t tick_cost;

void bsp_trace_switched_in(unsigned prio)
{
  uint32_t t = platform_micros();
  switches++;
  if (cur_prio == 0u) {
    idle_acc_us += t - idle_since_us;
  }
  cur_prio = (uint8_t)prio; /* пріоритет 0 — задача IDLE */
  if (cur_prio == 0u) {
    idle_since_us = t;
  }
}

void bsp_tick_cost(uint32_t cycles) { perf_add(&tick_cost, cycles); }

/* Події консолі (рядки, TX_DONE) — з IDLE, а коли IDLE не виконується — з хука тіку (con_events нижче) */
static volatile uint8_t con_busy;   /* IDLE зараз у con_events */
static volatile uint8_t idle_ticks; /* тіків поспіль без IDLE */
static void con_events(BaseType_t *woken);

/** Тік FreeRTOS: часові події QP (§5.6) і вікно завантаження CPU, 1 с. Контекст переривання: лише FromISR. */
void vApplicationTickHook(void)
{
  BaseType_t woken = pdFALSE;
  QTIMEEVT_TICK_FROM_ISR(0U, &woken, NULL);
  /* Процесор зайнятий понад 3 тіки (IDLE не виконується): події консолі — звідси, FromISR. Інакше команди й
   * відповіді стояли б, поки не звільниться процесор (sc5-break: 300 Гц). У звичайному режимі — лише з IDLE:
   * post з переривання в моделі Wokwi довгий для адресної фази I2C (журнал проблем ЛР5) */
  if (idle_ticks < 255u) {
    idle_ticks++;
  }
  if (idle_ticks > 3u && !con_busy) {
    con_events(&woken);
  }
#if APP_SCN == SCN_FAULTS || APP_SCN == SCN_QFLOOD_NOMARG
  if (qflood_armed) {
    qflood_from_isr(&woken);
  }
#endif
  static uint32_t ticks, t0_us, idle0_us;
  if (++ticks >= configTICK_RATE_HZ) {
    ticks = 0;
    uint32_t t = platform_micros();
    uint32_t idle = idle_acc_us + (cur_prio == 0u ? t - idle_since_us : 0u);
    uint32_t dt = t - t0_us;
    uint32_t di = idle - idle0_us;
    if (dt != 0u && t0_us != 0u) {
      meas_load((uint8_t)(di >= dt ? 0u : 100u - di * 100u / dt)); /* di < dt ≈ 10^6 мкс: di·100 < 2^32 */
    }
    t0_us = t;
    idle0_us = idle;
  }
  portYIELD_FROM_ISR(woken);
}

/* ---- Переривання -> події (лише FromISR, кожне закінчується portYIELD_FROM_ISR, §5.9) ---------- */
static QEvt const txDoneEvt = QEVT_INITIALIZER(TX_DONE_SIG);
static QEvt const auxDoneEvt = QEVT_INITIALIZER(AUX_DONE_SIG);
void bsp_btn_from_isr(void)
{
  BaseType_t woken = pdFALSE;
  uint32_t t;
  if (platform_btn_peek(&t)) {
    StampEvt *e;
    Q_NEW_X_FROM_ISR(e, StampEvt, 1U, BUTTON_SIG); /* натискання можна втратити з лічильником */
    if (e == NULL || (e->t = t, !QACTIVE_POST_X_FROM_ISR(AO_Controller, &e->super, 1U, &woken, NULL))) {
      g_meas.lost_lines++;
      platform_btn_arm(); /* інакше кнопка лишилась би заблокованою до BUTTON, якого не буде */
    }
  }
  portYIELD_FROM_ISR(woken);
}

/* Рядок команди: байти кладе в кільце переривання USART2 (лише драйвер, без QP — stm32c0xx_it.c), рядок збирає хук
 * простою прямо в LineEvt і надсилає Console на кінці рядка. Подія береться з пулу на першому символі */
static LineEvt *l_line; /* рядок, що збирається; NULL — між рядками */
static uint8_t l_len;
static uint8_t l_drop; /* пул вичерпано на початку рядка: решта рядка відкидається */

static void con_events(BaseType_t *woken)
{
  int c;
  while ((c = platform_con_getc()) >= 0) {
    uint32_t t_eol = 0;
    bool stamped = c == '\n' && platform_rx_eol_take(&t_eol); /* мітку '\n' забрати завжди: FIFO міток */
    if (c == '\r' || c == '\n') { /* кінець рядка; порожній рядок і друга половина "\r\n" — без події */
      if (l_line != NULL) {
        l_line->s[l_len] = '\0';
        l_line->stamped = stamped;
        l_line->t_eol = t_eol;
        bool ok = woken != NULL ? QACTIVE_POST_X_FROM_ISR(AO_Console, &l_line->super, 1U, woken, NULL)
                                : QACTIVE_POST_X(AO_Console, &l_line->super, 1U, NULL);
        if (!ok) {
          g_meas.lost_lines++;
        }
        l_line = NULL;
      }
      l_drop = 0;
      continue;
    }
    if (l_line == NULL && !l_drop) {
      if (woken != NULL) {
        Q_NEW_X_FROM_ISR(l_line, LineEvt, 1U, LINE_SIG);
      } else {
        l_line = Q_NEW_X(LineEvt, 1U, LINE_SIG);
      }
      if (l_line == NULL) {
        g_meas.lost_lines++; /* §9.3.4: потік рядків швидший за Console — втрата з лічильником */
        l_drop = 1;
        continue;
      }
      l_len = 0;
      l_line->overflow = 0;
    }
    if (l_line != NULL) {
      if (l_len + 1u < sizeof l_line->s) {
        l_line->s[l_len++] = (char)c;
      } else {
        l_line->overflow = 1; /* як cli_feed: задовгий рядок — ERR,unknown_command */
      }
    }
  }
  if (platform_con_tx_take_done()) {
    if (woken != NULL) {
      QACTIVE_POST_FROM_ISR(AO_Console, &txDoneEvt, woken, NULL);
    } else {
      QACTIVE_POST(AO_Console, &txDoneEvt, NULL);
    }
  }
}

/** Простій: події консолі. Кінець передачі -> TX_DONE, прийняті рядки -> LINE; задачним QACTIVE_POST, бо post з
 *  переривання в моделі Wokwi надто довгий для обміну I2C (platform.c, журнал проблем ЛР5) */
void vApplicationIdleHook(void)
{
  con_busy = 1; /* хук тіку не заходить у con_events, поки її виконує IDLE */
  idle_ticks = 0;
  con_events(NULL);
  con_busy = 0;
}

void bsp_aux_from_isr(void)
{
  BaseType_t woken = pdFALSE;
  if (platform_aux_tx_take_done()) {
    QACTIVE_POST_FROM_ISR(AO_Console, &auxDoneEvt, &woken, NULL);
  }
  portYIELD_FROM_ISR(woken);
}

/* ---- QP: старт, помилки ---------------------------------------------------------------------- */
static void fatal_line(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void fatal_line(const char *fmt, ...)
{
  char buf[96];
  va_list ap;
  va_start(ap, fmt);
  int n = app_vformat(buf, sizeof buf, fmt, ap);
  va_end(ap);
  platform_con_write(buf, (size_t)n < sizeof buf ? (size_t)n : sizeof buf - 1u);
}

void QF_onStartup(void)
{
#if APP_SCN == SCN_MUTEX
  scn_create();
#endif
  platform_con_start_rx(); /* USART2 RX і TX, пріоритет NVIC 2 (як ЛР4) */
  platform_aux_start_irq();
}

void QF_onCleanup(void) {}

/** Причина в лог і перезапуск МК (методичка §7.5 п. 5). module, id — з таблиці §6.7. */
Q_NORETURN Q_onError(char const *const module, int_t const id)
{
  taskDISABLE_INTERRUPTS();
  platform_con_tx_abort(); /* дописати синхронно, без ISR Console */
  fatal_line("\r\nFATAL Q_onError,module=%s,id=%d\r\n", module, (int)id);
  platform_reset();
  for (;;) {
  }
}

/** HardFault: configASSERT (udf) або збій. Адреса інструкції — зі стекованого кадру винятку (PSP або MSP). */
__attribute__((used)) void bsp_hardfault(const uint32_t *frame)
{
  platform_con_tx_abort();
  fatal_line("FATAL hardfault,pc=0x%lx,lr=0x%lx\r\n", (unsigned long)frame[6], (unsigned long)frame[5]);
  for (;;) {
  }
}

void vApplicationStackOverflowHook(TaskHandle_t t, char *name)
{
  (void)t;
  taskDISABLE_INTERRUPTS();
  platform_con_tx_abort();
  fatal_line("FATAL stack overflow in %s\r\n", name);
  for (;;) {
  }
}

void vApplicationGetIdleTaskMemory(StaticTask_t **tcb, StackType_t **stack, configSTACK_DEPTH_TYPE *words)
{
  static StaticTask_t idle_tcb;
  static StackType_t idle_stack[configMINIMAL_STACK_SIZE];
  *tcb = &idle_tcb;
  *stack = idle_stack;
  *words = configMINIMAL_STACK_SIZE;
}

/* FreeRTOS і QP не потребують snprintf: обгортка лишається для сумісності з ЛР4 (newlib-nano не тягнеться) */
int snprintf(char *buf, size_t size, const char *fmt, ...)
{
  va_list ap;
  va_start(ap, fmt);
  int n = app_vformat(buf, size, fmt, ap);
  va_end(ap);
  return n;
}

#if APP_MEAS
/* ---- Метрики ОС і QP (Console друкує рядок за рядком) ------------------------------------------- */
/* Задачі: AO від старшого пріоритету, потім IDLE. Дані — по дескриптору задачі (ulTaskGetRunTimeCounter,
 * uxTaskGetStackHighWaterMark), тож configUSE_TRACE_FACILITY не потрібен: формат рядків той самий, що в ЛР4 */
static unsigned l_ntask;
static TaskHandle_t l_task[QF_MAX_ACTIVE + 1U];
static uint16_t l_stack[QF_MAX_ACTIVE + 1U];
static uint32_t l_total;

static void tasks_snapshot(void)
{
  l_ntask = 0;
  for (unsigned p = QF_MAX_ACTIVE; p >= 1U; --p) {
    if (l_ao[p].ao != NULL) {
      l_task[l_ntask] = l_ao[p].ao->thread;
      l_stack[l_ntask++] = l_ao[p].stack_words;
    }
  }
  l_task[l_ntask] = xTaskGetIdleTaskHandle();
  l_stack[l_ntask++] = configMINIMAL_STACK_SIZE;
  l_total = portGET_RUN_TIME_COUNTER_VALUE();
}

/** Рядок TASKS у форматі vTaskGetRunTimeStatistics (V11.3.1): ім'я до configMAX_TASK_NAME_LEN-1, лічильник, %. */
static size_t task_line(char *buf, size_t size, TaskHandle_t h)
{
  size_t n = line(buf, size, "%s", pcTaskGetName(h));
  while (n < configMAX_TASK_NAME_LEN - 1u) {
    buf[n++] = ' ';
  }
  uint32_t cnt = ulTaskGetRunTimeCounter(h);
  uint32_t total = l_total / 100u;
  uint32_t pct = total ? cnt / total : 0u;
  if (pct > 0u) {
    return n + line(buf + n, size - n, "\t%u\t\t%u%%\r\n", (unsigned)cnt, (unsigned)pct);
  }
  return n + line(buf + n, size - n, "\t%u\t\t<1%%\r\n", (unsigned)cnt);
}

static size_t report_tasks(unsigned part, char *buf, size_t size)
{
  if (part == 0u) {
    tasks_snapshot();
    return line(buf, size, "TASKS,BEGIN,t_us=%lu\r\n", (unsigned long)platform_micros());
  }
  if (part <= l_ntask) {
    return task_line(buf, size, l_task[part - 1u]);
  }
  if (part == l_ntask + 1u) {
    return line(buf, size, "OSCNT log_lost=%lu rec_lost=%lu mode_lost=%lu i2c_busy=%lu sw=%lu\r\n",
                (unsigned long)g_meas.lost_logs, (unsigned long)g_meas.rec_lost, (unsigned long)g_meas.lost_defer,
                (unsigned long)g_meas.i2c_busy, (unsigned long)switches);
  }
#if APP_SCN == SCN_MUTEX
  if (part == l_ntask + 2u) { /* §9.3.1: очікування «шини» Sensor */
    return line(buf, size, "BUSWAIT n=%lu max_us=%lu timeouts=%lu\r\n", (unsigned long)bus_n,
                (unsigned long)bus_wait_max_us, (unsigned long)bus_timeouts);
  }
  part -= part > l_ntask + 2u;
#endif
  return part == l_ntask + 2u ? line(buf, size, "TASKS,END\r\n") : 0u;
}

#if !APP_LEAN
static size_t report_stack(unsigned part, char *buf, size_t size)
{
  if (part == 0u) {
    tasks_snapshot();
  }
  if (part < l_ntask) {
    TaskHandle_t h = l_task[part];
    return line(buf, size, "STACK task=%s free_min_words=%u size_words=%u\r\n", pcTaskGetName(h),
                (unsigned)uxTaskGetStackHighWaterMark(h), (unsigned)l_stack[part]);
  }
  if (part == l_ntask) {
    return line(buf, size, "STACK task=MSP used=%lu reserved=%lu\r\n", (unsigned long)platform_stack_used(),
                (unsigned long)platform_stack_size());
  }
  return 0;
}

#endif

#if !APP_LEAN
static QEvt const pingEvt = QEVT_INITIALIZER(PING_SIG);

static size_t report_ctxsw(unsigned part, char *buf, size_t size)
{
  if (part == 0u) { /* PING до Controller (пріоритет 6) — витіснення одразу після QACTIVE_POST (§8.1) */
    enum { N = 1000 };
    perf_stat_t sw = { 0, 0, 0, 0 };
    for (int i = 0; i < N; i++) {
      uint32_t t0 = platform_cycles();
      QACTIVE_POST(AO_Controller, &pingEvt, AO_Console);
      perf_add(&sw, g_meas.ping_t1 - t0);
    }
    return line(buf, size, "CTXSW n=%lu min_cyc=%lu avg_cyc=%lu max_cyc=%lu\r\n", (unsigned long)sw.count,
                (unsigned long)sw.min, (unsigned long)perf_avg(&sw), (unsigned long)sw.max);
  }
  if (part == 1u) {
    taskENTER_CRITICAL();
    perf_stat_t tc = tick_cost;
    taskEXIT_CRITICAL();
    return line(buf, size, "OSTICK hz=%u n=%lu min_cyc=%lu avg_cyc=%lu max_cyc=%lu\r\n", (unsigned)configTICK_RATE_HZ,
                (unsigned long)tc.count, (unsigned long)tc.min, (unsigned long)perf_avg(&tc), (unsigned long)tc.max);
  }
  return 0;
}

#endif

/** QSTAT (§8.4): черги AO за пріоритетом, черги відкладених подій, пули, втрати. */
static size_t report_qstat(unsigned part, char *buf, size_t size)
{
  unsigned k = 0; /* AO від старшого пріоритету; вільні пріоритети пропускаються */
  for (unsigned p = QF_MAX_ACTIVE; p >= 1U; --p) {
    const ao_info_t *i = &l_ao[p];
    if (i->ao != NULL && k++ == part) {
      return line(buf, size, "QUEUE %s max_used=%u/%u\r\n", i->name, i->qmax, i->qlen);
    }
  }
  part -= k;
  if (part < g_meas.ndefer) {
    const QEQueue *q = g_meas.defer[part].q;
    unsigned len = (unsigned)q->end + 1u; /* QEQueue_init: qLen + 1 з урахуванням frontEvt */
    return line(buf, size, "DEFER %s min_free=%u/%u\r\n", g_meas.defer[part].name, (unsigned)q->nMin, len);
  }
  part -= g_meas.ndefer;
  if (part < QF_MAX_EPOOL) {
    return line(buf, size, "POOL %u min_free=%u/%u\r\n", part + 1u, (unsigned)QF_getPoolMin((uint_fast8_t)(part + 1u)),
                l_pool[part]);
  }
  if (part == QF_MAX_EPOOL) {
    return line(buf, size, "LOST lines=%lu logs=%lu defer=%lu rec=%lu orient=%lu\r\n", (unsigned long)g_meas.lost_lines,
                (unsigned long)g_meas.lost_logs, (unsigned long)g_meas.lost_defer, (unsigned long)g_meas.rec_lost,
                (unsigned long)g_meas.orient_lost);
  }
  return 0;
}

size_t bsp_os_report(int id, unsigned part, char *buf, size_t size)
{
  switch ((cli_cmd_id_t)id) {
    case CLI_TASKS: return report_tasks(part, buf, size);
#if !APP_LEAN
    case CLI_STACK: return report_stack(part, buf, size);
#endif
    case CLI_HEAP: /* heap FreeRTOS прибрано: усі об'єкти статичні (§4.1 п. 8); формат рядка — ЛР4 */
      return part == 0u ? line(buf, size, "HEAP free=0 min_ever_free=0 total=0\r\n") : 0u;
#if !APP_LEAN /* збірки сценаріїв: на ctxsw немає місця, вартість перемикання міряє основна */
    case CLI_CTXSW: return report_ctxsw(part, buf, size);
#endif
    case CLI_QSTAT: return report_qstat(part, buf, size);
#if APP_SCN == SCN_FAULTS
    case CLI_FAULT_QFLOOD: return report_qflood(part, buf, size);
#endif
#if APP_LEAN
    case CLI_STACK:
    case CLI_CTXSW:
      return part == 0u ? line(buf, size, "ERR,meas_not_in_this_build\r\n") : 0u;
#endif
    default: /* сценарії §9.2–9.3 — окремі збірки (App/scenario.h) */
      return part == 0u ? line(buf, size, "ERR,needs_build_faults\r\n") : 0u;
  }
}
#else
size_t bsp_os_report(int id, unsigned part, char *buf, size_t size)
{
#if APP_SCN == SCN_QFLOOD_NOMARG /* збірка без вимірювань (перевірки QP не вміщаються разом з ними) */
  if (id == CLI_FAULT_QFLOOD) {
    return report_qflood(part, buf, size);
  }
#endif
  (void)id;
  (void)part;
  (void)buf;
  (void)size;
  return 0;
}
#endif /* APP_MEAS */
