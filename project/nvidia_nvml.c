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

typedef enum {
  NVML_CLOCK_GRAPHICS = 0,
  NVML_CLOCK_SM = 1,
  NVML_CLOCK_MEM = 2,
  NVML_CLOCK_VIDEO = 3,
} nvmlClockType_t;

typedef enum {
  NVML_TEMPERATURE_GPU = 0,
} nvmlTemperatureSensors_t;

typedef struct {
  unsigned long long total;
  unsigned long long free;
  unsigned long long used;
} nvmlMemory_v1_t;

typedef struct {
  unsigned int version;
  unsigned long long total;
  unsigned long long reserved;
  unsigned long long free;
  unsigned long long used;
} nvmlMemory_v2_t;

typedef struct {
  unsigned int pid;
  unsigned long long usedGpuMemory;
} nvmlProcessInfo_v1_t;

typedef struct {
  unsigned int pid;
  unsigned long long usedGpuMemory;
  unsigned int gpuInstanceId;
  unsigned int computeInstanceId;
} nvmlProcessInfo_v2_t;

typedef struct {
  unsigned int pid;
  unsigned long long usedGpuMemory;
  unsigned int gpuInstanceId;
  unsigned int computeInstanceId;
} nvmlProcessInfo_v3_t;

typedef struct {
  unsigned int pid;
  unsigned long long timeStamp;
  unsigned int smUtil;
  unsigned int memUtil;
  unsigned int encUtil;
  unsigned int decUtil;
} nvmlProcessUtilizationSample_t;

static nvmlReturn_t (*nvmlInit)(void);

static nvmlReturn_t (*nvmlShutdown)(void);

static nvmlReturn_t (*nvmlDeviceGetCount)(unsigned *deviceCount);

static nvmlReturn_t (*nvmlDeviceGetHandleByIndex)(unsigned index, nvmlDevice_t *device);

static const char *(*nvmlErrorString)(nvmlReturn_t result);

static nvmlReturn_t (*nvmlDeviceGetUtilizationRates)(nvmlDevice_t device, nvmlUtilization_t *utilization);

static nvmlReturn_t (*nvmlDeviceGetClockInfo)(nvmlDevice_t device, nvmlClockType_t type, unsigned int *clock);

static nvmlReturn_t (*nvmlDeviceGetMaxClockInfo)(nvmlDevice_t device, nvmlClockType_t type, unsigned int *clock);

static nvmlReturn_t (*nvmlDeviceGetTemperature)(nvmlDevice_t device, nvmlTemperatureSensors_t sensorType,
                                                unsigned int *temp);

static nvmlReturn_t (*nvmlDeviceGetPowerUsage)(nvmlDevice_t device, unsigned int *power);

static nvmlReturn_t (*nvmlDeviceGetEnforcedPowerLimit)(nvmlDevice_t device, unsigned int *limit);

static nvmlReturn_t (*nvmlDeviceGetMemoryInfo)(nvmlDevice_t device, nvmlMemory_v1_t *memory);

static nvmlReturn_t (*nvmlDeviceGetMemoryInfo_v2)(nvmlDevice_t device, nvmlMemory_v2_t *memory);

static nvmlReturn_t (*nvmlDeviceGetProcessUtilization)(nvmlDevice_t device, nvmlProcessUtilizationSample_t *utilization,
                                                       unsigned int *processSamplesCount,
                                                       unsigned long long lastSeenTimeStamp);

static nvmlReturn_t (*nvmlDeviceGetGraphicsRunningProcesses[4])(nvmlDevice_t device, unsigned *infoCount,
                                                                void *processInfo);

static nvmlReturn_t (*nvmlDeviceGetComputeRunningProcesses[4])(nvmlDevice_t device, unsigned *infoCount,
                                                               void *processInfo);

static nvmlReturn_t (*nvmlDeviceGetMPSComputeRunningProcesses[4])(nvmlDevice_t device, unsigned *infoCount,
                                                                  void *processInfo);

#define COMMON_PROCESS_LINEAR_REALLOC_INC 16

struct nvidia_process {
  unsigned pid;
  unsigned gpu_usage;
  unsigned char valid[1];
};

enum nvidia_process_valid {
  nvidia_process_gpu_usage_valid = 0,
  nvidia_process_valid_count,
};

#define SET_PROCESS_GPU_USAGE(p, v)                                                                                     \
  do {                                                                                                                   \
    (p)->gpu_usage = (v);                                                                                                \
    SET_VALID(nvidia_process_gpu_usage_valid, (p)->valid);                                                              \
  } while (0)

#define RESET_PROCESS_GPU_USAGE(p) RESET_VALID(nvidia_process_gpu_usage_valid, (p)->valid)

#define PROCESS_GPU_USAGE_VALID(p) IS_VALID(nvidia_process_gpu_usage_valid, (p)->valid)

static struct nvidia_process *processes;
static unsigned processes_count = 0;
static unsigned processes_array_size = 0;
static unsigned long long last_utilization_timestamp = 0;
static bool device_memory_shared_with_host = false;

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

  nvmlDeviceGetClockInfo = dlsym(libnvidia_ml_handle, "nvmlDeviceGetClockInfo");
  if (!nvmlDeviceGetClockInfo)
    goto init_error_clean_exit;

  nvmlDeviceGetMaxClockInfo = dlsym(libnvidia_ml_handle, "nvmlDeviceGetMaxClockInfo");
  if (!nvmlDeviceGetMaxClockInfo)
    goto init_error_clean_exit;

  nvmlDeviceGetTemperature = dlsym(libnvidia_ml_handle, "nvmlDeviceGetTemperature");
  if (!nvmlDeviceGetTemperature)
    goto init_error_clean_exit;

  nvmlDeviceGetPowerUsage = dlsym(libnvidia_ml_handle, "nvmlDeviceGetPowerUsage");
  if (!nvmlDeviceGetPowerUsage)
    goto init_error_clean_exit;

  nvmlDeviceGetEnforcedPowerLimit = dlsym(libnvidia_ml_handle, "nvmlDeviceGetEnforcedPowerLimit");
  if (!nvmlDeviceGetEnforcedPowerLimit)
    goto init_error_clean_exit;

  nvmlDeviceGetMemoryInfo_v2 = dlsym(libnvidia_ml_handle, "nvmlDeviceGetMemoryInfo_v2");
  nvmlDeviceGetMemoryInfo = dlsym(libnvidia_ml_handle, "nvmlDeviceGetMemoryInfo");
  if (!nvmlDeviceGetMemoryInfo_v2 && !nvmlDeviceGetMemoryInfo)
    goto init_error_clean_exit;

  nvmlDeviceGetProcessUtilization = dlsym(libnvidia_ml_handle, "nvmlDeviceGetProcessUtilization");

  nvmlDeviceGetGraphicsRunningProcesses[1] = dlsym(libnvidia_ml_handle, "nvmlDeviceGetGraphicsRunningProcesses");
  nvmlDeviceGetGraphicsRunningProcesses[2] = dlsym(libnvidia_ml_handle, "nvmlDeviceGetGraphicsRunningProcesses_v2");
  nvmlDeviceGetGraphicsRunningProcesses[3] = dlsym(libnvidia_ml_handle, "nvmlDeviceGetGraphicsRunningProcesses_v3");
  if (!nvmlDeviceGetGraphicsRunningProcesses[3] && !nvmlDeviceGetGraphicsRunningProcesses[2] &&
      !nvmlDeviceGetGraphicsRunningProcesses[1])
    goto init_error_clean_exit;

  nvmlDeviceGetComputeRunningProcesses[1] = dlsym(libnvidia_ml_handle, "nvmlDeviceGetComputeRunningProcesses");
  nvmlDeviceGetComputeRunningProcesses[2] = dlsym(libnvidia_ml_handle, "nvmlDeviceGetComputeRunningProcesses_v2");
  nvmlDeviceGetComputeRunningProcesses[3] = dlsym(libnvidia_ml_handle, "nvmlDeviceGetComputeRunningProcesses_v3");
  if (!nvmlDeviceGetComputeRunningProcesses[3] && !nvmlDeviceGetComputeRunningProcesses[2] &&
      !nvmlDeviceGetComputeRunningProcesses[1])
    goto init_error_clean_exit;

  nvmlDeviceGetMPSComputeRunningProcesses[1] = dlsym(libnvidia_ml_handle, "nvmlDeviceGetMPSComputeRunningProcesses");
  nvmlDeviceGetMPSComputeRunningProcesses[2] = dlsym(libnvidia_ml_handle, "nvmlDeviceGetMPSComputeRunningProcesses_v2");
  nvmlDeviceGetMPSComputeRunningProcesses[3] = dlsym(libnvidia_ml_handle, "nvmlDeviceGetMPSComputeRunningProcesses_v3");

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

  device_memory_shared_with_host = false;
  bool memory_info_probed = false;
  if (nvmlDeviceGetMemoryInfo_v2) {
    nvmlMemory_v2_t memory_info;
    memory_info.version = (unsigned int)sizeof(memory_info) | (2U << 24);
    nvmlReturn_t ret = nvmlDeviceGetMemoryInfo_v2(gpu0_device, &memory_info);
    memory_info_probed = ret == NVML_SUCCESS || ret == NVML_ERROR_NOT_SUPPORTED;
    device_memory_shared_with_host =
        ret == NVML_ERROR_NOT_SUPPORTED || (ret == NVML_SUCCESS && memory_info.total == 0);
  }
  if (!memory_info_probed && nvmlDeviceGetMemoryInfo) {
    nvmlMemory_v1_t memory_info;
    nvmlReturn_t ret = nvmlDeviceGetMemoryInfo(gpu0_device, &memory_info);
    device_memory_shared_with_host =
        ret == NVML_ERROR_NOT_SUPPORTED || (ret == NVML_SUCCESS && memory_info.total == 0);
  }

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
  device_memory_shared_with_host = false;
  free(processes);
  processes = NULL;
  processes_count = 0;
  processes_array_size = 0;
  last_utilization_timestamp = 0;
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

  bool graphics_clock_valid = false;
  unsigned graphics_clock = 0;
  unsigned sm_clock;

  last_nvml_return_status = nvmlDeviceGetClockInfo(gpu0_device, NVML_CLOCK_GRAPHICS, &graphics_clock);
  graphics_clock_valid = last_nvml_return_status == NVML_SUCCESS;

  last_nvml_return_status = nvmlDeviceGetClockInfo(gpu0_device, NVML_CLOCK_SM, &sm_clock);
  if (last_nvml_return_status == NVML_SUCCESS) {
    SET_GPUINFO_DYNAMIC(dynamic_info, sm_clock, sm_clock);
  }

  if (graphics_clock_valid && GPUINFO_DYNAMIC_FIELD_VALID(dynamic_info, sm_clock) &&
      graphics_clock < sm_clock)
    SET_GPUINFO_DYNAMIC(dynamic_info, gpu_clock_speed, sm_clock);
  else if (!graphics_clock_valid && GPUINFO_DYNAMIC_FIELD_VALID(dynamic_info, sm_clock))
    SET_GPUINFO_DYNAMIC(dynamic_info, gpu_clock_speed, sm_clock);
  else if (graphics_clock_valid)
    SET_GPUINFO_DYNAMIC(dynamic_info, gpu_clock_speed, graphics_clock);

  unsigned sm_clock_max;
  last_nvml_return_status = nvmlDeviceGetMaxClockInfo(gpu0_device, NVML_CLOCK_SM, &sm_clock_max);
  if (last_nvml_return_status == NVML_SUCCESS) {
    SET_GPUINFO_DYNAMIC(dynamic_info, sm_clock_max, sm_clock_max);
  }

  nvmlUtilization_t utilization_percentages;
  last_nvml_return_status = nvmlDeviceGetUtilizationRates(gpu0_device, &utilization_percentages);
  if (last_nvml_return_status == NVML_SUCCESS) {
    SET_GPUINFO_DYNAMIC(dynamic_info, gpu_util_rate, utilization_percentages.gpu);
  }

  last_nvml_return_status = nvmlDeviceGetTemperature(gpu0_device, NVML_TEMPERATURE_GPU, &dynamic_info->gpu_temp);
  if (last_nvml_return_status == NVML_SUCCESS) {
    SET_GPUINFO_DYNAMIC(dynamic_info, gpu_temp, dynamic_info->gpu_temp);
  }

  last_nvml_return_status = nvmlDeviceGetPowerUsage(gpu0_device, &dynamic_info->power_draw);
  if (last_nvml_return_status == NVML_SUCCESS) {
    SET_GPUINFO_DYNAMIC(dynamic_info, power_draw, dynamic_info->power_draw);
  }

  last_nvml_return_status = nvmlDeviceGetEnforcedPowerLimit(gpu0_device, &dynamic_info->power_draw_max);
  if (last_nvml_return_status == NVML_SUCCESS) {
    SET_GPUINFO_DYNAMIC(dynamic_info, power_draw_max, dynamic_info->power_draw_max);
  }

  bool got_meminfo = false;
  if (device_memory_shared_with_host) {
    RESET_GPUINFO_DYNAMIC(dynamic_info, system_total_memory);
    RESET_GPUINFO_DYNAMIC(dynamic_info, system_free_memory);
    unsigned long long total_bytes = 0, free_bytes = 0;
    FILE *fp = fopen("/proc/meminfo", "r");
    if (fp) {
      char content[8192] = {0};
      fread(content, 1, sizeof(content) - 1, fp);
      bool read_failed = ferror(fp);
      fclose(fp);
      if (!read_failed && nvidia_nvml_parse_meminfo(content, &total_bytes, &free_bytes)) {
        SET_GPUINFO_DYNAMIC(dynamic_info, system_total_memory, total_bytes);
        SET_GPUINFO_DYNAMIC(dynamic_info, system_free_memory, free_bytes);
      }
    }
    return true;
  }

  if (nvmlDeviceGetMemoryInfo_v2) {
    nvmlMemory_v2_t memory_info;
    memory_info.version = (unsigned int)sizeof(memory_info) | (2U << 24);
    last_nvml_return_status = nvmlDeviceGetMemoryInfo_v2(gpu0_device, &memory_info);
    if (last_nvml_return_status == NVML_SUCCESS && memory_info.total != 0) {
      got_meminfo = true;
      SET_GPUINFO_DYNAMIC(dynamic_info, total_memory, memory_info.total);
      SET_GPUINFO_DYNAMIC(dynamic_info, used_memory, memory_info.used);
    }
  }
  if (!got_meminfo && nvmlDeviceGetMemoryInfo) {
    nvmlMemory_v1_t memory_info;
    last_nvml_return_status = nvmlDeviceGetMemoryInfo(gpu0_device, &memory_info);
    if (last_nvml_return_status == NVML_SUCCESS && memory_info.total != 0) {
      SET_GPUINFO_DYNAMIC(dynamic_info, total_memory, memory_info.total);
      SET_GPUINFO_DYNAMIC(dynamic_info, used_memory, memory_info.used);
    }
  }

  return true;
}

static void *nvidia_process_reallocarray(void *ptr, size_t nmemb, size_t size) {
  if (size && nmemb > -1 / size)
    return NULL;
  return realloc(ptr, nmemb * size);
}

static void nvidia_process_get_running_processes(void) {
  bool validProcessGathering = false;
  for (unsigned version = 3; !validProcessGathering && version > 0; version--) {
    size_t sizeof_nvmlProcessInfo;
    switch (version) {
    case 3:
      sizeof_nvmlProcessInfo = sizeof(nvmlProcessInfo_v3_t);
      break;
    case 2:
      sizeof_nvmlProcessInfo = sizeof(nvmlProcessInfo_v2_t);
      break;
    default:
      sizeof_nvmlProcessInfo = sizeof(nvmlProcessInfo_v1_t);
      break;
    }

    processes_count = 0;
    static size_t array_size = 0;
    static void *retrieved_infos = NULL;
    unsigned graphical_count = 0, compute_count = 0, recovered_count;
    bool process_query_failed = false;
    if (nvmlDeviceGetGraphicsRunningProcesses[version]) {
    retry_query_graphical:
      recovered_count = (unsigned)array_size;
      last_nvml_return_status = nvmlDeviceGetGraphicsRunningProcesses[version](gpu0_device, &recovered_count,
                                                                              retrieved_infos);
      if (last_nvml_return_status == NVML_ERROR_INSUFFICIENT_SIZE) {
        array_size += COMMON_PROCESS_LINEAR_REALLOC_INC;
        retrieved_infos = nvidia_process_reallocarray(retrieved_infos, array_size, sizeof_nvmlProcessInfo);
        if (!retrieved_infos) {
          perror("Could not re-allocate memory: ");
          exit(EXIT_FAILURE);
        }
        goto retry_query_graphical;
      }
      if (last_nvml_return_status == NVML_SUCCESS) {
        validProcessGathering = true;
        graphical_count = recovered_count;
      } else if (last_nvml_return_status != NVML_ERROR_NOT_SUPPORTED &&
                 last_nvml_return_status != NVML_ERROR_FUNCTION_NOT_FOUND) {
        process_query_failed = true;
      }
    }

    if (nvmlDeviceGetComputeRunningProcesses[version]) {
    retry_query_compute:
      recovered_count = (unsigned)(array_size - graphical_count);
      last_nvml_return_status = nvmlDeviceGetComputeRunningProcesses[version](
          gpu0_device, &recovered_count, (char *)retrieved_infos + graphical_count * sizeof_nvmlProcessInfo);
      if (last_nvml_return_status == NVML_ERROR_INSUFFICIENT_SIZE) {
        array_size += COMMON_PROCESS_LINEAR_REALLOC_INC;
        retrieved_infos = nvidia_process_reallocarray(retrieved_infos, array_size, sizeof_nvmlProcessInfo);
        if (!retrieved_infos) {
          perror("Could not re-allocate memory: ");
          exit(EXIT_FAILURE);
        }
        goto retry_query_compute;
      }
      if (last_nvml_return_status == NVML_SUCCESS) {
        validProcessGathering = true;
        compute_count = recovered_count;
      } else if (last_nvml_return_status != NVML_ERROR_NOT_SUPPORTED &&
                 last_nvml_return_status != NVML_ERROR_FUNCTION_NOT_FOUND) {
        process_query_failed = true;
      }
    }

    if (nvmlDeviceGetMPSComputeRunningProcesses[version]) {
    retry_query_compute_MPS:
      recovered_count = (unsigned)(array_size - graphical_count - compute_count);
      last_nvml_return_status = nvmlDeviceGetMPSComputeRunningProcesses[version](
          gpu0_device, &recovered_count,
          (char *)retrieved_infos + (graphical_count + compute_count) * sizeof_nvmlProcessInfo);
      if (last_nvml_return_status == NVML_ERROR_INSUFFICIENT_SIZE) {
        array_size += COMMON_PROCESS_LINEAR_REALLOC_INC;
        retrieved_infos = nvidia_process_reallocarray(retrieved_infos, array_size, sizeof_nvmlProcessInfo);
        if (!retrieved_infos) {
          perror("Could not re-allocate memory: ");
          exit(EXIT_FAILURE);
        }
        goto retry_query_compute_MPS;
      }
      if (last_nvml_return_status == NVML_SUCCESS) {
        validProcessGathering = true;
        compute_count += recovered_count;
      } else if (last_nvml_return_status != NVML_ERROR_NOT_SUPPORTED &&
                 last_nvml_return_status != NVML_ERROR_FUNCTION_NOT_FOUND) {
        process_query_failed = true;
      }
    }

    if (!validProcessGathering)
      continue;

    (void)process_query_failed;
    processes_count = graphical_count + compute_count;
    if (processes_count > processes_array_size) {
      processes_array_size = processes_count + COMMON_PROCESS_LINEAR_REALLOC_INC;
      struct nvidia_process *resized = realloc(processes, (size_t)processes_array_size * sizeof(*processes));
      if (!resized) {
        perror("Could not allocate memory: ");
        exit(EXIT_FAILURE);
      }
      processes = resized;
    }
    memset(processes, 0, (size_t)processes_count * sizeof(*processes));
    for (unsigned i = 0; i < processes_count; ++i) {
      switch (version) {
      case 2: {
        nvmlProcessInfo_v2_t *pinfo = (nvmlProcessInfo_v2_t *)retrieved_infos;
        processes[i].pid = pinfo[i].pid;
      } break;
      case 3: {
        nvmlProcessInfo_v3_t *pinfo = (nvmlProcessInfo_v3_t *)retrieved_infos;
        processes[i].pid = pinfo[i].pid;
      } break;
      default: {
        nvmlProcessInfo_v1_t *pinfo = (nvmlProcessInfo_v1_t *)retrieved_infos;
        processes[i].pid = pinfo[i].pid;
      } break;
      }
    }
  }

  unsigned unique_count = 0;
  for (unsigned i = 0; i < processes_count; ++i) {
    struct nvidia_process *process = &processes[i];
    unsigned match = 0;
    while (match < unique_count && processes[match].pid != process->pid)
      ++match;
    if (match == unique_count) {
      processes[unique_count++] = *process;
    } else {
      struct nvidia_process *existing = &processes[match];
      if (PROCESS_GPU_USAGE_VALID(process) &&
          (!PROCESS_GPU_USAGE_VALID(existing) || process->gpu_usage > existing->gpu_usage))
        SET_PROCESS_GPU_USAGE(existing, process->gpu_usage);
    }
  }
  processes_count = unique_count;
}

static void nvidia_process_get_process_utilization(void) {
  if (processes_count && nvmlDeviceGetProcessUtilization) {
    unsigned samples_count = 0;
    nvmlReturn_t retval =
        nvmlDeviceGetProcessUtilization(gpu0_device, NULL, &samples_count, last_utilization_timestamp);
    if (retval != NVML_ERROR_INSUFFICIENT_SIZE && retval != NVML_ERROR_NOT_FOUND)
      return;
    if (retval == NVML_ERROR_INSUFFICIENT_SIZE && samples_count > 0) {
      nvmlProcessUtilizationSample_t *samples = malloc(samples_count * sizeof(*samples));
      retval = nvmlDeviceGetProcessUtilization(gpu0_device, samples, &samples_count, last_utilization_timestamp);
      if (retval == NVML_ERROR_NOT_FOUND) {
        samples_count = 0;
      } else if (retval != NVML_SUCCESS) {
        free(samples);
        return;
      }
      unsigned long long newest_timestamp_candidate = last_utilization_timestamp;
      for (unsigned i = 0; i < samples_count; ++i) {
        bool process_matched = false;
        for (unsigned j = 0; !process_matched && j < processes_count; ++j) {
          if (processes[j].pid == samples[i].pid && samples[i].smUtil <= 100 && samples[i].encUtil <= 100 &&
              samples[i].decUtil <= 100 && samples[i].timeStamp > last_utilization_timestamp) {
            if (samples[i].timeStamp > newest_timestamp_candidate)
              newest_timestamp_candidate = samples[i].timeStamp;
            SET_PROCESS_GPU_USAGE(&processes[j], samples[i].smUtil);
            process_matched = true;
          }
        }
      }
      last_utilization_timestamp = newest_timestamp_candidate;
      free(samples);
    }
  }
  for (unsigned j = 0; j < processes_count; ++j) {
    if (!PROCESS_GPU_USAGE_VALID(&processes[j]))
      SET_PROCESS_GPU_USAGE(&processes[j], 0);
  }
}

void nvidia_nvml_process_merge(struct gpuinfo_dynamic_info *dynamic_info) {

  bool validReportedGpuRate = GPUINFO_DYNAMIC_FIELD_VALID(dynamic_info, gpu_util_rate);
  unsigned reportedGpuRate = dynamic_info->gpu_util_rate;
  RESET_GPUINFO_DYNAMIC(dynamic_info, gpu_util_rate);

  processes_count = 0;
  nvidia_process_get_running_processes();
  nvidia_process_get_process_utilization();

  for (unsigned j = 0; j < processes_count; ++j) {
    if (PROCESS_GPU_USAGE_VALID(&processes[j])) {
      if (GPUINFO_DYNAMIC_FIELD_VALID(dynamic_info, gpu_util_rate)) {
        unsigned sum = dynamic_info->gpu_util_rate + processes[j].gpu_usage;
        SET_GPUINFO_DYNAMIC(dynamic_info, gpu_util_rate, sum > 100 ? 100u : sum);
      } else {
        SET_GPUINFO_DYNAMIC(dynamic_info, gpu_util_rate,
                            processes[j].gpu_usage > 100 ? 100u : processes[j].gpu_usage);
      }
    }
  }

  if (!GPUINFO_DYNAMIC_FIELD_VALID(dynamic_info, gpu_util_rate) && validReportedGpuRate) {
    SET_GPUINFO_DYNAMIC(dynamic_info, gpu_util_rate, reportedGpuRate);
  } else if (GPUINFO_DYNAMIC_FIELD_VALID(dynamic_info, gpu_util_rate) && validReportedGpuRate) {
    SET_GPUINFO_DYNAMIC(dynamic_info, gpu_util_rate,
                        (dynamic_info->gpu_util_rate > reportedGpuRate ? dynamic_info->gpu_util_rate
                                                                        : reportedGpuRate));
  }
}

bool nvidia_nvml_parse_meminfo(const char *content,
                               unsigned long long *total_bytes,
                               unsigned long long *free_bytes) {
  unsigned long long mem_total_kb = 0, mem_available_kb = 0;
  bool have_total = false, have_available = false;
  const char *p = content;
  while (*p) {
    char line[256];
    size_t line_len = 0;
    for (; line_len + 1 < sizeof(line) && p[line_len] != '\n'; ++line_len)
      line[line_len] = p[line_len];
    line[line_len] = '\0';
    if (sscanf(line, "MemTotal: %llu kB", &mem_total_kb) == 1)
      have_total = true;
    if (sscanf(line, "MemAvailable: %llu kB", &mem_available_kb) == 1)
      have_available = true;
    if (have_total && have_available)
      break;
    p += line_len + 1;
  }
  if (!have_total || !have_available || mem_total_kb == 0 || mem_total_kb > ULLONG_MAX / 1024 ||
      mem_available_kb > ULLONG_MAX / 1024)
    return false;

  unsigned long long total = mem_total_kb * 1024;
  unsigned long long available = mem_available_kb * 1024;
  if (available > total)
    available = total;
  *total_bytes = total;
  *free_bytes = available;
  return true;
}

struct nvidia_memory_display nvidia_nvml_memory_display(const struct gpuinfo_dynamic_info *info) {
  struct nvidia_memory_display display = {false, 0, 0};
  if (GPUINFO_DYNAMIC_FIELD_VALID(info, total_memory) && GPUINFO_DYNAMIC_FIELD_VALID(info, used_memory)) {
    display.valid = true;
    display.total = info->total_memory;
    display.used = info->used_memory;
    return display;
  }
  if (GPUINFO_DYNAMIC_FIELD_VALID(info, system_total_memory) &&
      GPUINFO_DYNAMIC_FIELD_VALID(info, system_free_memory) &&
      info->system_free_memory <= info->system_total_memory) {
    display.valid = true;
    display.total = info->system_total_memory;
    display.used = info->system_total_memory - info->system_free_memory;
  }
  return display;
}
