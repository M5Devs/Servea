# Servea build entry point.
#
#   make          build every toolkit binary
#   make test     build and run unit + integration tests
#   make clean    remove build artifacts

CC ?= cc
CFLAGS ?= -O2

CSTD := -std=c11
WARNINGS := -Wall -Wextra -Werror -Wshadow -Wstrict-prototypes \
            -Wmissing-prototypes
CPPFLAGS += -D_POSIX_C_SOURCE=200809L -D_DEFAULT_SOURCE
LDLIBS += -pthread -lm

COMMON_DIR := toolkit/common
COMMON_INC := $(COMMON_DIR)/include
COMMON_SRCS := $(wildcard $(COMMON_DIR)/src/*.c)
COMMON_OBJS := $(COMMON_SRCS:.c=.o)
COMMON_DEPS := $(COMMON_OBJS:.o=.d)
COMMON_LIB := $(COMMON_DIR)/libservea.a

BENCH_DIR := toolkit/bench
BENCH_INC := $(BENCH_DIR)/include
BENCH_BIN := $(BENCH_DIR)/servea-bench
BENCH_SRCS := $(wildcard $(BENCH_DIR)/src/*.c)
BENCH_OBJS := $(BENCH_SRCS:.c=.o)
BENCH_DEPS := $(BENCH_OBJS:.o=.d)

GUARD_DIR := toolkit/guard
GUARD_INC := $(GUARD_DIR)/include
GUARD_BIN := $(GUARD_DIR)/servea-guard
GUARD_SRCS := $(wildcard $(GUARD_DIR)/src/*.c)
GUARD_OBJS := $(GUARD_SRCS:.c=.o)
GUARD_DEPS := $(GUARD_OBJS:.o=.d)

CLAIM_DIR := toolkit/claim
CLAIM_INC := $(CLAIM_DIR)/include
CLAIM_BIN := $(CLAIM_DIR)/servea-claim
CLAIM_SRCS := $(wildcard $(CLAIM_DIR)/src/*.c)
CLAIM_OBJS := $(CLAIM_SRCS:.c=.o)
CLAIM_DEPS := $(CLAIM_OBJS:.o=.d)

BINS := $(BENCH_BIN) $(GUARD_BIN) $(CLAIM_BIN)

UNIT_TESTS := tests/unit/test_json tests/unit/test_util \
              tests/unit/test_guard_policy tests/unit/test_guard_proc \
              tests/unit/test_guard_args tests/unit/test_sha256 \
              tests/unit/test_claim_token tests/unit/test_claim_sshkey \
              tests/unit/test_claim_state
UNIT_DEPS := $(UNIT_TESTS:%=%.d)

ALL_CFLAGS := $(CSTD) $(CFLAGS) $(WARNINGS)

.PHONY: all test unit-test clean

all: $(BINS)

$(COMMON_LIB): $(COMMON_OBJS)
	rm -f $@
	ar rcs $@ $^

$(BENCH_BIN): $(BENCH_OBJS) $(COMMON_LIB)
	$(CC) $(ALL_CFLAGS) -o $@ $(BENCH_OBJS) $(COMMON_LIB) $(LDLIBS)

$(GUARD_BIN): $(GUARD_OBJS) $(COMMON_LIB)
	$(CC) $(ALL_CFLAGS) -o $@ $(GUARD_OBJS) $(COMMON_LIB) $(LDLIBS)

$(CLAIM_BIN): $(CLAIM_OBJS) $(COMMON_LIB)
	$(CC) $(ALL_CFLAGS) -o $@ $(CLAIM_OBJS) $(COMMON_LIB) $(LDLIBS)

$(COMMON_DIR)/src/%.o: $(COMMON_DIR)/src/%.c
	$(CC) $(CPPFLAGS) $(ALL_CFLAGS) -I$(COMMON_INC) -MMD -MP -c -o $@ $<

$(BENCH_DIR)/src/%.o: $(BENCH_DIR)/src/%.c
	$(CC) $(CPPFLAGS) $(ALL_CFLAGS) -I$(COMMON_INC) -I$(BENCH_INC) \
		-MMD -MP -c -o $@ $<

$(GUARD_DIR)/src/%.o: $(GUARD_DIR)/src/%.c
	$(CC) $(CPPFLAGS) $(ALL_CFLAGS) -I$(COMMON_INC) -I$(GUARD_INC) \
		-MMD -MP -c -o $@ $<

$(CLAIM_DIR)/src/%.o: $(CLAIM_DIR)/src/%.c
	$(CC) $(CPPFLAGS) $(ALL_CFLAGS) -I$(COMMON_INC) -I$(CLAIM_INC) \
		-MMD -MP -c -o $@ $<

tests/unit/test_json: tests/unit/test_json.c $(COMMON_LIB)
	$(CC) $(CPPFLAGS) $(ALL_CFLAGS) -I$(COMMON_INC) -MMD -MP -o $@ $< \
		$(COMMON_LIB) $(LDLIBS)

tests/unit/test_util: tests/unit/test_util.c $(COMMON_LIB)
	$(CC) $(CPPFLAGS) $(ALL_CFLAGS) -I$(COMMON_INC) -MMD -MP -o $@ $< \
		$(COMMON_LIB) $(LDLIBS)

tests/unit/test_guard_policy: tests/unit/test_guard_policy.c \
		$(GUARD_DIR)/src/policy.c $(COMMON_LIB)
	$(CC) $(CPPFLAGS) $(ALL_CFLAGS) -I$(COMMON_INC) -I$(GUARD_INC) \
		-MMD -MP -o $@ tests/unit/test_guard_policy.c \
		$(GUARD_DIR)/src/policy.c $(COMMON_LIB) $(LDLIBS)

tests/unit/test_guard_proc: tests/unit/test_guard_proc.c \
		$(GUARD_DIR)/src/proc.c $(COMMON_LIB)
	$(CC) $(CPPFLAGS) $(ALL_CFLAGS) -I$(COMMON_INC) -I$(GUARD_INC) \
		-MMD -MP -o $@ tests/unit/test_guard_proc.c \
		$(GUARD_DIR)/src/proc.c $(COMMON_LIB) $(LDLIBS)

tests/unit/test_guard_args: tests/unit/test_guard_args.c \
		$(GUARD_DIR)/src/args.c $(COMMON_LIB)
	$(CC) $(CPPFLAGS) $(ALL_CFLAGS) -I$(COMMON_INC) -I$(GUARD_INC) \
		-MMD -MP -o $@ tests/unit/test_guard_args.c \
		$(GUARD_DIR)/src/args.c $(COMMON_LIB) $(LDLIBS)

tests/unit/test_sha256: tests/unit/test_sha256.c $(COMMON_LIB)
	$(CC) $(CPPFLAGS) $(ALL_CFLAGS) -I$(COMMON_INC) -MMD -MP -o $@ \
		tests/unit/test_sha256.c $(COMMON_LIB) $(LDLIBS)

tests/unit/test_claim_token: tests/unit/test_claim_token.c \
		$(CLAIM_DIR)/src/token.c $(COMMON_LIB)
	$(CC) $(CPPFLAGS) $(ALL_CFLAGS) -I$(COMMON_INC) -I$(CLAIM_INC) \
		-MMD -MP -o $@ tests/unit/test_claim_token.c \
		$(CLAIM_DIR)/src/token.c $(COMMON_LIB) $(LDLIBS)

tests/unit/test_claim_sshkey: tests/unit/test_claim_sshkey.c \
		$(CLAIM_DIR)/src/sshkey.c $(COMMON_LIB)
	$(CC) $(CPPFLAGS) $(ALL_CFLAGS) -I$(COMMON_INC) -I$(CLAIM_INC) \
		-MMD -MP -o $@ tests/unit/test_claim_sshkey.c \
		$(CLAIM_DIR)/src/sshkey.c $(COMMON_LIB) $(LDLIBS)

tests/unit/test_claim_state: tests/unit/test_claim_state.c \
		$(CLAIM_DIR)/src/state.c $(CLAIM_DIR)/src/token.c \
		$(COMMON_LIB)
	$(CC) $(CPPFLAGS) $(ALL_CFLAGS) -I$(COMMON_INC) -I$(CLAIM_INC) \
		-MMD -MP -o $@ tests/unit/test_claim_state.c \
		$(CLAIM_DIR)/src/state.c $(CLAIM_DIR)/src/token.c \
		$(COMMON_LIB) $(LDLIBS)


unit-test: $(UNIT_TESTS)
	@set -e; for t in $(UNIT_TESTS); do \
		echo "RUN $$t"; \
		./$$t; \
	done

test: all unit-test
	python3 tests/test_bench.py
	python3 tests/test_guard.py
	python3 tests/test_prep.py
	python3 tests/test_win_prep.py
	python3 tests/test_claim.py
	python3 tests/test_relay.py
	python3 tests/test_hub.py

clean:
	rm -f $(BINS) $(BENCH_OBJS) $(BENCH_DEPS) $(GUARD_OBJS) $(GUARD_DEPS) \
		$(CLAIM_OBJS) $(CLAIM_DEPS) \
		$(COMMON_OBJS) $(COMMON_DEPS) $(COMMON_LIB) $(UNIT_TESTS) $(UNIT_DEPS)
	rm -rf tests/__pycache__ win-bootstrap/__pycache__ hub/__pycache__ hub/.claim-state
	rm -f hub/*.db hub/*.db-wal hub/*.db-shm

-include $(COMMON_DEPS) $(BENCH_DEPS) $(GUARD_DEPS) $(CLAIM_DEPS) $(UNIT_DEPS)
