# SPDX-License-Identifier: GPL-3.0-or-later
# ALETHEIA OS - top-level build for the userspace services, CLI and Qt GUI.

CC      ?= gcc
PYTHON  ?= python3
CFLAGS  ?= -std=gnu11 -O2 -g -Wall -Wextra -Wno-unused-parameter -pthread
INCLUDES := -Icommon -Imodule1-242757/src -Imodule2-242709/src -Imodule3-242727/src
LDLIBS  := -pthread -lsqlite3

BUILD   := build
OBJ     := $(BUILD)/obj

COMMON_OBJS := $(OBJ)/common.o $(OBJ)/protocol.o $(OBJ)/sha256.o $(OBJ)/blake2b.o
BINS := $(BUILD)/aletheia-verify $(BUILD)/verify_worker \
        $(BUILD)/custodyd $(BUILD)/chain_check $(BUILD)/protect_ctl \
        $(BUILD)/aletheia $(BUILD)/acq_worker
TEST_BINS := $(BUILD)/hash_test

.PHONY: all bins gui test-bins tests test experiments xv6-test vm-test clean distclean

all: bins
	@if command -v qmake6 >/dev/null 2>&1 || command -v qmake >/dev/null 2>&1; then \
		$(MAKE) gui; \
	else \
		echo "qmake6 not found: skipped Qt GUI (userspace binaries built in $(BUILD)/)"; \
	fi

bins: $(BINS)

$(OBJ):
	@mkdir -p $(OBJ)

# ---- shared library layer -------------------------------------------------
$(OBJ)/common.o: common/common.c common/common.h | $(OBJ)
	$(CC) $(CFLAGS) $(INCLUDES) -c $< -o $@

$(OBJ)/protocol.o: common/protocol.c common/protocol.h common/common.h | $(OBJ)
	$(CC) $(CFLAGS) $(INCLUDES) -c $< -o $@

$(OBJ)/sha256.o: common/sha256.c common/sha256.h | $(OBJ)
	$(CC) $(CFLAGS) $(INCLUDES) -c $< -o $@

$(OBJ)/blake2b.o: common/blake2b.c common/blake2b.h | $(OBJ)
	$(CC) $(CFLAGS) $(INCLUDES) -c $< -o $@

# ---- Member 1 (242757): verification service and worker -------------------
$(BUILD)/verify_worker: module1-242757/src/verify_worker.c $(COMMON_OBJS) | $(OBJ)
	$(CC) $(CFLAGS) $(INCLUDES) module1-242757/src/verify_worker.c $(COMMON_OBJS) -o $@ $(LDLIBS)

$(BUILD)/aletheia-verify: module1-242757/src/aletheia_verify.c module2-242709/src/db.c $(COMMON_OBJS) | $(OBJ)
	$(CC) $(CFLAGS) $(INCLUDES) module1-242757/src/aletheia_verify.c module2-242709/src/db.c $(COMMON_OBJS) -o $@ $(LDLIBS)

# ---- Member 2 (242709): custody database, daemon, chain checker, protection
$(BUILD)/custodyd: module2-242709/src/custodyd.c module2-242709/src/db.c $(COMMON_OBJS) | $(OBJ)
	$(CC) $(CFLAGS) $(INCLUDES) module2-242709/src/custodyd.c module2-242709/src/db.c $(COMMON_OBJS) -o $@ $(LDLIBS)

$(BUILD)/chain_check: module2-242709/src/chain_check.c module2-242709/src/db.c $(COMMON_OBJS) | $(OBJ)
	$(CC) $(CFLAGS) $(INCLUDES) module2-242709/src/chain_check.c module2-242709/src/db.c $(COMMON_OBJS) -o $@ $(LDLIBS)

$(BUILD)/protect_ctl: module2-242709/tools/protect_ctl.c module2-242709/src/db.c $(COMMON_OBJS) | $(OBJ)
	$(CC) $(CFLAGS) $(INCLUDES) module2-242709/tools/protect_ctl.c module2-242709/src/db.c $(COMMON_OBJS) -o $@ $(LDLIBS)

# ---- Member 3 (242727): CLI orchestrator, acquisition worker, identity -----
$(BUILD)/aletheia: module3-242727/src/aletheia.c module3-242727/src/identity.c module2-242709/src/db.c $(COMMON_OBJS) | $(OBJ)
	$(CC) $(CFLAGS) $(INCLUDES) module3-242727/src/aletheia.c module3-242727/src/identity.c module2-242709/src/db.c $(COMMON_OBJS) -o $@ $(LDLIBS)

$(BUILD)/acq_worker: module3-242727/src/acq_worker.c $(COMMON_OBJS) | $(OBJ)
	$(CC) $(CFLAGS) $(INCLUDES) module3-242727/src/acq_worker.c $(COMMON_OBJS) -o $@ $(LDLIBS)

# ---- Qt shared application (app/) -----------------------------------------
gui:
	@cd app && (command -v qmake6 >/dev/null 2>&1 && qmake6 aletheia.pro || qmake aletheia.pro) && $(MAKE)
	@test -x $(BUILD)/aletheia-gui && echo "built $(BUILD)/aletheia-gui"

# ---- Tests and experiments -------------------------------------------------
$(BUILD)/hash_test: tests/hash_test.c $(COMMON_OBJS) | $(OBJ)
	$(CC) $(CFLAGS) $(INCLUDES) tests/hash_test.c $(COMMON_OBJS) -o $@ $(LDLIBS)

test-bins: $(TEST_BINS)

experiment-bins: $(BUILD)/gen_journal

$(BUILD)/gen_journal: graphs/gen_journal.c module2-242709/src/db.c $(COMMON_OBJS) | $(OBJ)
	$(CC) $(CFLAGS) $(INCLUDES) graphs/gen_journal.c module2-242709/src/db.c $(COMMON_OBJS) -o $@ $(LDLIBS)

tests: all test-bins
	bash tests/run_tests.sh
	$(PYTHON) -m unittest discover -s module1-242757/tests -p 'test_*.py' -v
	bash tests/test_source_identity.sh

test: tests

experiments: bins experiment-bins
	bash graphs/run_experiments.sh

xv6-test:
	bash tests/run_xv6_tests.sh

# Extra feature on the patched kernel: make vm-test KERNEL=.../bzImage
vm-test: bins
	@test -n "$(KERNEL)" || { echo "usage: make vm-test KERNEL=linux-6.12/arch/x86/boot/bzImage"; exit 2; }
	bash extra-feature/vm/run-vm.sh "$(KERNEL)" test extra-feature/results
	mv extra-feature/results/protection_experiment.csv graphs/
	rm -f extra-feature/results/exit-code
	$(PYTHON) graphs/experiment.py --only-protection

clean:
	rm -rf $(BUILD) app/Makefile app/.qmake.stash
	rm -f extra-feature/experiment/attempt_write extra-feature/experiment/attempt_discard
	find . -name '*.o' -not -path './xv6/*' -delete 2>/dev/null || true
	find . -name '__pycache__' -type d -prune -exec rm -rf {} + 2>/dev/null || true

distclean: clean
	$(MAKE) -C xv6 clean 2>/dev/null || true
