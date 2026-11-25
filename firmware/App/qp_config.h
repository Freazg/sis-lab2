/**
 * @file    qp_config.h
 * @brief   Конфігурація QP/C 8.1.6 (шаблон templates/qp_config.h, методичка ЛР5 §7.5).
 */
#ifndef QP_CONFIG_H_
#define QP_CONFIG_H_

#define QP_API_VERSION      0
#define QF_MAX_ACTIVE       6U  /* пріоритети AO 2..6 (App/ao.h); configMAX_PRIORITIES = 7, як у ЛР4 */
#define QF_MAX_EPOOL        2U  /* малі події (≤ 40 Б) і текст/рядки (TextEvt) */
#define QF_MAX_TICK_RATE    1U  /* одна частота тіку: тік FreeRTOS */
#define QF_TIMEEVT_CTR_SIZE 4U
#define QF_EQUEUE_CTR_SIZE  1U
#define QF_MPOOL_CTR_SIZE   1U  /* у пулі менше 256 блоків */

/* Внутрішні перевірки контрактів QP (FuSa): документована опція Q_UNSAFE їх вимикає. Основна збірка ЛР5 — без
 * них: разом з усіма командами ЛР3–ЛР5 прошивка інакше не вміщається у 32 КБ (розрахунок — docs/qp-design.md).
 * Збірки сценаріїв §9.3.4–9.3.5 (переповнення черги, вичерпання пулу -> Q_onError) — з APP_QP_CHECKS=1. */
#ifndef APP_QP_CHECKS
#define APP_QP_CHECKS 0
#endif
#if !APP_QP_CHECKS
#define Q_UNSAFE
#endif

#endif /* QP_CONFIG_H_ */
