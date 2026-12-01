#ifndef DGXTRACE_NVIDIA_NVML_H__
#define DGXTRACE_NVIDIA_NVML_H__

#include <limits.h>
#include <stdbool.h>
#include <stdint.h>

#define IS_VALID(x, y) ((y)[(x) / CHAR_BIT] & (1 << ((x) % CHAR_BIT)))
#define SET_VALID(x, y) ((y)[(x) / CHAR_BIT] |= (1 << ((x) % CHAR_BIT)))
#define RESET_VALID(x, y) ((y)[(x) / CHAR_BIT] &= ~(1 << ((x) % CHAR_BIT)))
#define RESET_ALL(y) memset(y, 0, sizeof(y))

#define SET_VALUE(structPtr, field, value, prefix)                                                                     \
  do {                                                                                                                 \
    (structPtr)->field = (value);                                                                                      \
    SET_VALID(prefix##field##_valid, (structPtr)->valid);                                                              \
  } while (0)
#define INVALIDATE_VALUE(structPtr, field, prefix)                                                                     \
  do {                                                                                                                 \
    RESET_VALID(prefix##field##_valid, (structPtr)->valid);                                                            \
  } while (0)
#define VALUE_IS_VALID(structPtr, field, prefix) IS_VALID(prefix##field##_valid, (structPtr)->valid)

#define SET_GPUINFO_DYNAMIC(structPtr, field, value) SET_VALUE(structPtr, field, value, gpuinfo_)
#define RESET_GPUINFO_DYNAMIC(structPtr, field) INVALIDATE_VALUE(structPtr, field, gpuinfo_)
#define GPUINFO_DYNAMIC_FIELD_VALID(structPtr, field) VALUE_IS_VALID(structPtr, field, gpuinfo_)

enum gpuinfo_dynamic_info_valid {
  gpuinfo_gpu_util_rate_valid = 0,
  gpuinfo_gpu_temp_valid,
  gpuinfo_sm_clock_valid,
  gpuinfo_sm_clock_max_valid,
  gpuinfo_power_draw_valid,
  gpuinfo_power_draw_max_valid,
  gpuinfo_gpu_clock_speed_valid,
  gpuinfo_total_memory_valid,
  gpuinfo_used_memory_valid,
  gpuinfo_system_total_memory_valid,
  gpuinfo_system_free_memory_valid,
  gpuinfo_dynamic_info_count,
};

struct gpuinfo_dynamic_info {
  unsigned gpu_util_rate;
  unsigned gpu_temp;
  unsigned sm_clock;
  unsigned sm_clock_max;
  unsigned power_draw;
  unsigned power_draw_max;
  unsigned gpu_clock_speed;
  unsigned long long total_memory;
  unsigned long long used_memory;
  unsigned long long system_total_memory;
  unsigned long long system_free_memory;
  unsigned char valid[(gpuinfo_dynamic_info_count + CHAR_BIT - 1) / CHAR_BIT];
};

struct nvidia_memory_display {
  bool valid;
  unsigned long long total;
  unsigned long long used;
};

bool nvidia_nvml_init(unsigned *device_count);

void nvidia_nvml_shutdown(void);

const char *nvidia_nvml_last_error_string(void);

bool nvidia_nvml_refresh_dynamic_info(struct gpuinfo_dynamic_info *dynamic_info);

void nvidia_nvml_process_merge(struct gpuinfo_dynamic_info *dynamic_info);

struct nvidia_memory_display nvidia_nvml_memory_display(const struct gpuinfo_dynamic_info *info);

bool nvidia_nvml_parse_meminfo(const char *content,
                               unsigned long long *total_bytes,
                               unsigned long long *free_bytes);

#endif // DGXTRACE_NVIDIA_NVML_H__
