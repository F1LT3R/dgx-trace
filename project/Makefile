CC      ?= cc
CFLAGS  ?= -O2
CFLAGS  += -std=gnu11 -Wall -Wextra -Wno-unused-parameter
LDFLAGS += -ldl

UNAME_S := $(shell uname -s)

all: svtop svtopTests svtopE2E libnvidia-ml.so.1

svtop: svtop.c nvidia_nvml.c interface_ring_buffer.c
	$(CC) $(CFLAGS) -o $@ svtop.c nvidia_nvml.c interface_ring_buffer.c $(LDFLAGS)

svtopTests: tests/svtopTests.c interface_ring_buffer.c
	$(CC) $(CFLAGS) -o $@ tests/svtopTests.c interface_ring_buffer.c $(LDFLAGS)

svtopE2E: tests/svtopE2E.c
	$(CC) $(CFLAGS) -o $@ tests/svtopE2E.c

ifeq ($(UNAME_S),Darwin)
libnvidia-ml.so.1: tests/fake_nvml.c
	$(CC) $(CFLAGS) -dynamiclib -o $@ tests/fake_nvml.c
else
libnvidia-ml.so.1: tests/fake_nvml.c
	$(CC) $(CFLAGS) -shared -fPIC -o $@ tests/fake_nvml.c
endif

test: all
	./svtopTests
	./svtopE2E ./svtop .

clean:
	rm -f svtop svtopTests svtopE2E libnvidia-ml.so.1

.PHONY: all test clean
