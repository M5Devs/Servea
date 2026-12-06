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

BENCH_DIR := toolkit/bench
BENCH_INC := $(BENCH_DIR)/include
BENCH_BIN := $(BENCH_DIR)/servea-bench
BENCH_SRCS := $(wildcard $(BENCH_DIR)/src/*.c)
BENCH_OBJS := $(BENCH_SRCS:.c=.o)
BENCH_DEPS := $(BENCH_OBJS:.o=.d)

UNIT_TESTS := tests/unit/test_json tests/unit/test_util
UNIT_DEPS := $(UNIT_TESTS:%=%.d)

ALL_CFLAGS := $(CSTD) $(CFLAGS) $(WARNINGS)

.PHONY: all test unit-test clean

all: $(BENCH_BIN)

$(BENCH_BIN): $(BENCH_OBJS)
	$(CC) $(ALL_CFLAGS) -o $@ $^ $(LDLIBS)

$(BENCH_DIR)/src/%.o: $(BENCH_DIR)/src/%.c
	$(CC) $(CPPFLAGS) $(ALL_CFLAGS) -I$(BENCH_INC) -MMD -MP -c -o $@ $<

tests/unit/test_json: tests/unit/test_json.c $(BENCH_DIR)/src/json.c
	$(CC) $(CPPFLAGS) $(ALL_CFLAGS) -I$(BENCH_INC) -MMD -MP \
		-o $@ tests/unit/test_json.c $(BENCH_DIR)/src/json.c $(LDLIBS)

tests/unit/test_util: tests/unit/test_util.c $(BENCH_DIR)/src/util.c
	$(CC) $(CPPFLAGS) $(ALL_CFLAGS) -I$(BENCH_INC) -MMD -MP \
		-o $@ tests/unit/test_util.c $(BENCH_DIR)/src/util.c $(LDLIBS)

unit-test: $(UNIT_TESTS)
	@set -e; for t in $(UNIT_TESTS); do \
		echo "RUN $$t"; \
		./$$t; \
	done

test: all unit-test
	python3 tests/test_bench.py

clean:
	rm -f $(BENCH_BIN) $(BENCH_OBJS) $(BENCH_DEPS) $(UNIT_TESTS) $(UNIT_DEPS)
	rm -rf tests/__pycache__

-include $(BENCH_DEPS) $(UNIT_DEPS)
