#include <stdlib.h>

typedef enum nvmlReturn_enum {
  NVML_SUCCESS = 0,
  NVML_ERROR_UNINITIALIZED = 1,
  NVML_ERROR_INVALID_ARGUMENT = 2,
  NVML_ERROR_NOT_SUPPORTED = 3,
  NVML_ERROR_NO_PERMISSION = 4,
  NVML_ERROR_NOT_FOUND = 6,
  NVML_ERROR_INSUFFICIENT_SIZE = 7,
  NVML_ERROR_FUNCTION_NOT_FOUND = 13,
  NVML_ERROR_UNKNOWN = 999,
} nvmlReturn_t;

typedef struct nvmlDevice_st *nvmlDevice_t;

typedef struct {
  unsigned int gpu;
  unsigned int memory;
} nvmlUtilization_t;

static unsigned fake_utilization_sequence(unsigned call) {
  return (call * 37u + 11u) % 101u;
}

static unsigned utilization_calls;

static int fake_count(void) {
  const char *count = getenv("FAKE_NVML_COUNT");
  if (count && atoi(count) == 0)
    return 0;
  return 1;
}

static int fake_init_fails(void) {
  const char *fail = getenv("FAKE_NVML_FAIL");
  return fail && atoi(fail) == 1;
}

static int fake_utilization_fails(void) {
  const char *fail = getenv("FAKE_NVML_UTIL_FAIL");
  return fail && atoi(fail) == 1;
}

nvmlReturn_t nvmlInit_v2(void) {
  if (fake_init_fails())
    return NVML_ERROR_NO_PERMISSION;
  return NVML_SUCCESS;
}

nvmlReturn_t nvmlShutdown(void) {
  return NVML_SUCCESS;
}

nvmlReturn_t nvmlDeviceGetCount_v2(unsigned *deviceCount) {
  *deviceCount = (unsigned)fake_count();
  return NVML_SUCCESS;
}

nvmlReturn_t nvmlDeviceGetHandleByIndex_v2(unsigned index, nvmlDevice_t *device) {
  if (index >= (unsigned)fake_count())
    return NVML_ERROR_INVALID_ARGUMENT;
  *device = (nvmlDevice_t)0x1234;
  return NVML_SUCCESS;
}

const char *nvmlErrorString(nvmlReturn_t result) {
  (void)result;
  return "Fake NVML error";
}

nvmlReturn_t nvmlDeviceGetUtilizationRates(nvmlDevice_t device, nvmlUtilization_t *utilization) {
  (void)device;
  if (fake_utilization_fails())
    return NVML_ERROR_NOT_SUPPORTED;
  utilization->gpu = fake_utilization_sequence(utilization_calls);
  utilization->memory = 0;
  utilization_calls++;
  return NVML_SUCCESS;
}
