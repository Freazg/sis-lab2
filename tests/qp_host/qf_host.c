/**
 * @file    qf_host.c
 * @brief   Хостовий «кооперативний» QF для тестів: QActive_start без задачі, диспетчеризація від старшого
 *          пріоритету, Q_onError через longjmp (tests/doubles/ao_host.c).
 */
#define QP_IMPL
#include "qp_port.h"
#include "qsafe.h"

#include <setjmp.h>
#include <stdio.h>
#include <stdlib.h>

uint_fast8_t QF_intLock_;
char const *host_err_module;
int host_err_id;
jmp_buf *host_err_jmp; /* не NULL — тест чекає Q_onError */

void QF_INIT_CFGCHK_(void) { QTimeEvt_init(); }

int_t QF_run(void) { return 0; }
void QF_stop(void) {}

void QActive_start(QActive *const me, QPrioSpec const prioSpec, QEvtPtr *const qSto, uint_fast16_t const qLen,
                   void *const stkSto, uint_fast16_t const stkSize, void const *const par)
{
  Q_UNUSED_PAR(stkSto);
  Q_UNUSED_PAR(stkSize);
  me->prio = (uint8_t)(prioSpec & 0xFFU);
  me->pthre = (uint8_t)(prioSpec >> 8U);
  QActive_register_(me);
  QEQueue_init(&me->eQueue, qSto, qLen);
  QASM_INIT(&me->super, par, me->prio);
}

bool host_dispatch_one(void)
{
  for (uint_fast8_t p = QF_MAX_ACTIVE; p != 0U; --p) {
    QActive *a = QActive_registry_[p];
    if (a != NULL && a->eQueue.frontEvt.e != NULL) {
      QEvt const *e = QActive_get_(a);
      QASM_DISPATCH(&a->super, e, a->prio);
      QF_gc(e);
      return true;
    }
  }
  return false;
}

Q_NORETURN Q_onError(char const *const module, int_t const id)
{
  host_err_module = module;
  host_err_id = (int)id;
  if (host_err_jmp != NULL) {
    longjmp(*host_err_jmp, 1);
  }
  fprintf(stderr, "Q_onError %s:%d\n", module, (int)id);
  abort();
}
