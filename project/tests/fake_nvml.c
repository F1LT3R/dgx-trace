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

typedef enum {
  NVML_CLOCK_GRAPHICS = 0,
  NVML_CLOCK_SM = 1,
  NVML_CLOCK_MEM = 2,
  NVML_CLOCK_VIDEO = 3,
} nvmlClockType_t;

typedef enum {
  NVML_TEMPERATURE_GPU = 0,
} nvmlTemperatureSensors_t;

static unsigned fake_calls;

static unsigned fake_utilization(unsigned tick) {
  return (tick * 37u + 11u) % 101u;
}

static unsigned fake_temperature(unsigned tick) {
  return 60u + (tick * 7u) % 20u;
}

static unsigned fake_sm_clock(unsigned tick) {
  return 1500u + (tick * 111u) % 1000u;
}

static unsigned fake_power_mw(unsigned tick) {
  return 20000u + (tick * 1371u) % 30000u;
}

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
  utilization->gpu = fake_utilization(fake_calls);
  utilization->memory = 0;
  return NVML_SUCCESS;
}

nvmlReturn_t nvmlDeviceGetTemperature(nvmlDevice_t device, nvmlTemperatureSensors_t sensor, unsigned int *temp) {
  (void)device;
  (void)sensor;
  *temp = fake_temperature(fake_calls);
  return NVML_SUCCESS;
}

nvmlReturn_t nvmlDeviceGetClockInfo(nvmlDevice_t device, nvmlClockType_t type, unsigned int *clock) {
  (void)device;
  (void)type;
  *clock = fake_sm_clock(fake_calls);
  return NVML_SUCCESS;
}

nvmlReturn_t nvmlDeviceGetMaxClockInfo(nvmlDevice_t device, nvmlClockType_t type, unsigned int *clock) {
  (void)device;
  (void)type;
  *clock = 2600;
  return NVML_SUCCESS;
}

nvmlReturn_t nvmlDeviceGetPowerUsage(nvmlDevice_t device, unsigned int *power) {
  (void)device;
  *power = fake_power_mw(fake_calls);
  return NVML_SUCCESS;
}

nvmlReturn_t nvmlDeviceGetEnforcedPowerLimit(nvmlDevice_t device, unsigned int *limit) {
  (void)device;
  *limit = 50000;
  fake_calls++;
  return NVML_SUCCESS;
}
