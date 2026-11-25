##############################################################################
# tests/Makefile — хостові тести (звичайний gcc, без плати).
#   make -C tests          — зібрати й запустити всі тести
#   make -C tests coverage — те саме з gcov + звіт gcovr для Devices/ і App/
#
# Фреймворк: Unity v2.6.1 (tests/vendor/unity, коміт cbcd08f).
# Test doubles: tests/doubles/ (fake I2C, mock SPI, fake SPI-flash, fake time, fake app_hw).
# ЛР5: QP/C на хості — tests/qp_host (порт без потоків: черги QEQueue, диспетчеризація від старшого
# пріоритету), сеанс прошивки — tests/doubles/ao_host.c. App/bsp.c (FreeRTOS) у хостову збірку не входить.
##############################################################################

CC       ?= gcc
FW        = ../firmware
BUILD     = build
COV_MIN  ?= 90   # мінімальне покриття рядків Devices/+App/, % (обґрунтування — docs/lab2-report.md)

SRC_DEV  = $(wildcard $(FW)/Devices/*.c)
SRC_APP  = $(filter-out $(FW)/App/bsp.c,$(wildcard $(FW)/App/*.c))
QPC      = $(FW)/Middlewares/qpc
SRC_QP   = $(addprefix $(QPC)/src/qf/,qep_hsm.c qf_act.c qf_actq.c qf_defer.c qf_dyn.c qf_mem.c qf_qact.c \
           qf_qeq.c qf_time.c) qp_host/qf_host.c
OBJ_QP   = $(addprefix $(BUILD)/qp/,$(notdir $(SRC_QP:.c=.o)))
SRC_DBL  = $(wildcard doubles/*.c)
UNITY    = vendor/unity/unity.c

TESTS    = $(patsubst %.c,%,$(wildcard test_*.c))

INC      = -I$(FW)/Devices -I$(FW)/App -Iqp_host -I$(QPC)/include -Idoubles -Ivendor/unity -Ivectors
DEFS     = -DUNITY_INCLUDE_DOUBLE -DAPP_QP_CHECKS=1
CFLAGS   = -std=gnu11 -O0 -g -Wall -Wextra -Werror -Wshadow $(INC) $(DEFS)
QPFLAGS  = -std=gnu11 -O0 -g -Wall -Wno-unused-parameter $(INC) $(DEFS)
LDLIBS   = -lm

ifeq ($(COVERAGE),1)
CFLAGS  += --coverage -fprofile-update=atomic
endif

.PHONY: all run coverage clean

all: run

$(BUILD):
	mkdir -p $@

$(BUILD)/qp/%.o: $(QPC)/src/qf/%.c | $(BUILD)
	mkdir -p $(BUILD)/qp && $(CC) $(QPFLAGS) -c $< -o $@
$(BUILD)/qp/%.o: qp_host/%.c qp_host/qp_port.h | $(BUILD)
	mkdir -p $(BUILD)/qp && $(CC) $(QPFLAGS) -c $< -o $@

$(BUILD)/%: %.c $(SRC_DEV) $(SRC_APP) $(SRC_DBL) $(UNITY) $(OBJ_QP) $(wildcard vectors/*.h doubles/*.h $(FW)/Devices/*.h $(FW)/App/*.h) | $(BUILD)
	$(CC) $(CFLAGS) $< $(SRC_DEV) $(SRC_APP) $(SRC_DBL) $(UNITY) $(OBJ_QP) -o $@ $(LDLIBS)

run: $(addprefix $(BUILD)/,$(TESTS))
	@fail=0; for t in $^; do echo "=== $$t"; ./$$t || fail=1; done; exit $$fail

coverage:
	rm -rf $(BUILD)
	$(MAKE) COVERAGE=1 run
	gcovr --root $(FW) --object-directory . --filter '$(FW)/Devices/' --filter '$(FW)/App/' \
	      --print-summary --txt $(BUILD)/coverage.txt --fail-under-line $(strip $(COV_MIN)) .
	@cat $(BUILD)/coverage.txt

clean:
	rm -rf $(BUILD) *.gcda *.gcno
