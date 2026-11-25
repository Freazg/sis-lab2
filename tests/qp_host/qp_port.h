/**
 * @file    qp_port.h
 * @brief   Хостовий порт QP/C 8.1.6 для тестів (на основі ports/qube): нативні черги QEQueue, без потоків і
 *          переривань. Диспетчеризацію від старшого пріоритету робить tests/qp_host/qf_host.c.
 */
#ifndef QP_PORT_H_
#define QP_PORT_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "qp_config.h"

#define Q_NORETURN _Noreturn void
#define Q_ASSERT_STATIC(expr_) _Static_assert((expr_), "QP static assert")

#define QACTIVE_EQUEUE_TYPE QEQueue
#define QACTIVE_OS_OBJ_TYPE void *
#define QACTIVE_THREAD_TYPE void const *

#define QF_CRIT_STAT    uint_fast8_t crit_stat_;
#define QF_CRIT_ENTRY() (crit_stat_ = QF_intLock_++)
#define QF_CRIT_EXIT()  (QF_intLock_ = crit_stat_)
#define QF_CRIT_EST()   (++QF_intLock_)

#include "qequeue.h"
#include "qmpool.h"
#include "qp.h"

extern uint_fast8_t QF_intLock_;

#ifdef QP_IMPL
#define QF_SCHED_STAT_
#define QF_SCHED_LOCK_(dummy) ((void)0)
#define QF_SCHED_UNLOCK_()    ((void)0)
#define QACTIVE_EQUEUE_WAIT_(me_)   ((void)0)
#define QACTIVE_EQUEUE_SIGNAL_(me_) ((void)0)
#define QF_EPOOL_TYPE_ QMPool
#define QF_EPOOL_INIT_(p_, poolSto_, poolSize_, evtSize_) (QMPool_init(&(p_), (poolSto_), (poolSize_), (evtSize_)))
#define QF_EPOOL_EVENT_SIZE_(p_)          (QMPool_getBlockSize(&(p_)))
#define QF_EPOOL_GET_(p_, e_, m_, qsId_)  ((e_) = (QEvt *)QMPool_get(&(p_), (m_), (qsId_)))
#define QF_EPOOL_PUT_(p_, e_, qsId_)      (QMPool_put(&(p_), (e_), (qsId_)))
#define QF_EPOOL_USE_(ePool_)             (QMPool_getUse(ePool_))
#define QF_EPOOL_FREE_(ePool_)            ((uint16_t)(ePool_)->nFree)
#define QF_EPOOL_MIN_(ePool_)             ((uint16_t)(ePool_)->nMin)
#include "qp_pkg.h"
#endif /* QP_IMPL */

/* ---- Обв'язка тестів ---------------------------------------------------- */
/** Диспетчеризувати одну подію AO з найвищим пріоритетом; false — усі черги порожні. */
bool host_dispatch_one(void);
/** Останній Q_onError: модуль і номер (тест ловить його через host_expect_error). */
extern char const *host_err_module;
extern int host_err_id;

#endif /* QP_PORT_H_ */
