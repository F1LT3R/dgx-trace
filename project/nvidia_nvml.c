#include "nvidia_nvml.h"

#include <dlfcn.h>
#include <errno.h>
#include <limits.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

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

static nvmlReturn_t (*nvmlInit)(void);

static nvmlReturn_t (*nvmlShutdown)(void);

static nvmlReturn_t (*nvmlDeviceGetCount)(unsigned *deviceCount);

static nvmlReturn_t (*nvmlDeviceGetHandleByIndex)(unsigned index, nvmlDevice_t *device);

static const char *(*nvmlErrorString)(nvmlReturn_t result);

static nvmlReturn_t (*nvmlDeviceGetUtilizationRates)(nvmlDevice_t device, nvmlUtilization_t *utilization);

static void *libnvidia_ml_handle;

static nvmlDevice_t gpu0_device;

static nvmlReturn_t last_nvml_return_status = NVML_SUCCESS;
static char local_error_message[256];
static const char *local_error_string = NULL;
static bool last_init_failure_allowed_retry = false;

static void set_local_error(const char *message) {
  snprintf(local_error_message, sizeof(local_error_message), "%s", message);
  local_error_string = local_error_message;
}

static bool nvidia_nvml_init_with_lib(const char *libname) {

  libnvidia_ml_handle = dlopen(libname, RTLD_LAZY);
  if (!libnvidia_ml_handle) {
    set_local_error(dlerror());
    last_init_failure_allowed_retry = true;
    return false;
  }
  last_init_failure_allowed_retry = true;

  nvmlInit = dlsym(libnvidia_ml_handle, "nvmlInit_v2");
  if (!nvmlInit)
    nvmlInit = dlsym(libnvidia_ml_handle, "nvmlInit");
  if (!nvmlInit)
    goto init_error_clean_exit;

  nvmlShutdown = dlsym(libnvidia_ml_handle, "nvmlShutdown");
  if (!nvmlShutdown)
    goto init_error_clean_exit;

  nvmlDeviceGetCount = dlsym(libnvidia_ml_handle, "nvmlDeviceGetCount_v2");
  if (!nvmlDeviceGetCount)
    nvmlDeviceGetCount = dlsym(libnvidia_ml_handle, "nvmlDeviceGetCount");
  if (!nvmlDeviceGetCount)
    goto init_error_clean_exit;

  nvmlDeviceGetHandleByIndex = dlsym(libnvidia_ml_handle, "nvmlDeviceGetHandleByIndex_v2");
  if (!nvmlDeviceGetHandleByIndex)
    nvmlDeviceGetHandleByIndex = dlsym(libnvidia_ml_handle, "nvmlDeviceGetHandleByIndex");
  if (!nvmlDeviceGetHandleByIndex)
    goto init_error_clean_exit;

  nvmlErrorString = dlsym(libnvidia_ml_handle, "nvmlErrorString");
  if (!nvmlErrorString)
    goto init_error_clean_exit;

  nvmlDeviceGetUtilizationRates = dlsym(libnvidia_ml_handle, "nvmlDeviceGetUtilizationRates");
  if (!nvmlDeviceGetUtilizationRates)
    goto init_error_clean_exit;

  last_nvml_return_status = nvmlInit();
  if (last_nvml_return_status != NVML_SUCCESS) {
    set_local_error(nvmlErrorString(last_nvml_return_status));
    last_init_failure_allowed_retry = false;
    goto init_error_clean_exit;
  }
  local_error_string = NULL;

  return true;

init_error_clean_exit:
  dlclose(libnvidia_ml_handle);
  libnvidia_ml_handle = NULL;
  return false;
}

bool nvidia_nvml_init(unsigned *device_count) {

  *device_count = 0;
  static const char *const nvml_libs[] = {"libnvidia-ml.so.1", "libnvidia-ml.so"};

  for (size_t i = 0; i < sizeof(nvml_libs) / sizeof(*nvml_libs); ++i) {
    if (nvidia_nvml_init_with_lib(nvml_libs[i]))
      break;
    if (!last_init_failure_allowed_retry)
      break;
  }
  if (!libnvidia_ml_handle)
    return false;

  unsigned num_devices;
  last_nvml_return_status = nvmlDeviceGetCount(&num_devices);
  if (last_nvml_return_status != NVML_SUCCESS)
    return false;

  *device_count = num_devices;
  if (num_devices == 0)
    return true;

  last_nvml_return_status = nvmlDeviceGetHandleByIndex(0, &gpu0_device);
  if (last_nvml_return_status != NVML_SUCCESS)
    return false;

  return true;
}

void nvidia_nvml_shutdown(void) {

  if (libnvidia_ml_handle) {
    nvmlShutdown();
    dlclose(libnvidia_ml_handle);
    libnvidia_ml_handle = NULL;
  }
  gpu0_device = NULL;
  last_nvml_return_status = NVML_SUCCESS;
  local_error_string = NULL;
}

const char *nvidia_nvml_last_error_string(void) {
  if (local_error_string) {
    return local_error_string;
  } else if (libnvidia_ml_handle && nvmlErrorString) {
    return nvmlErrorString(last_nvml_return_status);
  } else {
    return "An unanticipated error occurred while accessing NVIDIA GPU "
           "information\n";
  }
}

bool nvidia_nvml_refresh_dynamic_info(struct gpuinfo_dynamic_info *dynamic_info) {

  RESET_ALL(dynamic_info->valid);

  nvmlUtilization_t utilization_percentages;
  last_nvml_return_status = nvmlDeviceGetUtilizationRates(gpu0_device, &utilization_percentages);
  if (last_nvml_return_status == NVML_SUCCESS) {
    SET_GPUINFO_DYNAMIC(dynamic_info, gpu_util_rate, utilization_percentages.gpu);
  }

  return true;
}
