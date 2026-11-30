CC      ?= cc
CFLAGS  ?= -O2
CFLAGS  += -std=gnu11 -Wall -Wextra -Wno-unused-parameter
LDFLAGS += -ldl

UNAME_S := $(shell uname -s)

HDRS = sparkline.h metrics.h nvidia_nvml.h interface_ring_buffer.h

all: dgxtrace dgxtraceTests dgxtraceE2E libnvidia-ml.so.1

dgxtrace: dgxtrace.c nvidia_nvml.c interface_ring_buffer.c $(HDRS)
	$(CC) $(CFLAGS) -o $@ dgxtrace.c nvidia_nvml.c interface_ring_buffer.c $(LDFLAGS)

dgxtraceTests: tests/dgxtraceTests.c interface_ring_buffer.c $(HDRS)
	$(CC) $(CFLAGS) -o $@ tests/dgxtraceTests.c interface_ring_buffer.c $(LDFLAGS)

dgxtraceE2E: tests/dgxtraceE2E.c sparkline.h
	$(CC) $(CFLAGS) -o $@ tests/dgxtraceE2E.c

ifeq ($(UNAME_S),Darwin)
libnvidia-ml.so.1: tests/fake_nvml.c
	$(CC) $(CFLAGS) -dynamiclib -o $@ tests/fake_nvml.c
else
libnvidia-ml.so.1: tests/fake_nvml.c
	$(CC) $(CFLAGS) -shared -fPIC -o $@ tests/fake_nvml.c
endif

test: all
	./dgxtraceTests
	./dgxtraceE2E ./dgxtrace .

clean:
	rm -f dgxtrace dgxtraceTests dgxtraceE2E libnvidia-ml.so.1

.PHONY: all test clean
