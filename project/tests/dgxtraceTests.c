#include "../nvidia_nvml.c"
#include "../metrics.h"
#include "../plot.h"
#include "../sparkline.h"
#include "../heat.h"
#include "../dash.h"
#include "../interface_ring_buffer.h"

#include <stdio.h>
#include <string.h>

#define CHECK(condition)                                                                                               \
  do {                                                                                                                 \
    if (!(condition)) {                                                                                                \
      fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #condition);                                                  \
      return false;                                                                                                    \
    }                                                                                                                  \
  } while (0)

static nvmlReturn_t fake_util_status = NVML_SUCCESS;
static unsigned fake_util_gpu = 42;
static nvmlReturn_t fake_temp_status = NVML_SUCCESS;
static unsigned fake_temp = 74;
static nvmlReturn_t fake_clock_status = NVML_SUCCESS;
static unsigned fake_sm = 2340;
static unsigned fake_sm_max = 2600;
static nvmlReturn_t fake_power_status = NVML_SUCCESS;
static unsigned fake_power_mw = 38000;
static nvmlReturn_t fake_power_max_status = NVML_SUCCESS;
static unsigned fake_graphics = 2400;
static unsigned fake_power_max_mw = 200000;

static nvmlReturn_t fake_utilization(nvmlDevice_t device, nvmlUtilization_t *value) {
  (void)device;
  value->gpu = fake_util_gpu;
  value->memory = 0;
  return fake_util_status;
}

static nvmlReturn_t fake_temperature(nvmlDevice_t device, nvmlTemperatureSensors_t sensor, unsigned int *temp) {
  (void)device;
  (void)sensor;
  *temp = fake_temp;
  return fake_temp_status;
}

static nvmlReturn_t fake_clock(nvmlDevice_t device, nvmlClockType_t type, unsigned int *clock) {
  (void)device;
  if (type == NVML_CLOCK_SM)
    *clock = fake_sm;
  else
    *clock = fake_graphics;
  return fake_clock_status;
}

static nvmlReturn_t fake_max_clock(nvmlDevice_t device, nvmlClockType_t type, unsigned int *clock) {
  (void)device;
  (void)type;
  *clock = fake_sm_max;
  return fake_clock_status;
}

static nvmlReturn_t fake_power(nvmlDevice_t device, unsigned int *power) {
  (void)device;
  *power = fake_power_mw;
  return fake_power_status;
}

static nvmlReturn_t fake_power_limit(nvmlDevice_t device, unsigned int *limit) {
  (void)device;
  *limit = fake_power_max_mw;
  return fake_power_max_status;
}

static unsigned fake_running_pids[4];
static unsigned fake_running_count;
static unsigned fake_proc_pid;
static unsigned fake_proc_sm;
static unsigned long long fake_proc_ts;
static unsigned fake_proc_samples;

static nvmlReturn_t fake_graphics_processes(nvmlDevice_t device, unsigned *count, void *infos) {
  (void)device;
  nvmlProcessInfo_v1_t *p = (nvmlProcessInfo_v1_t *)infos;
  if (!p || *count < fake_running_count) {
    *count = fake_running_count;
    return NVML_ERROR_INSUFFICIENT_SIZE;
  }
  for (unsigned i = 0; i < fake_running_count; ++i) {
    p[i].pid = fake_running_pids[i];
    p[i].usedGpuMemory = 0;
  }
  *count = fake_running_count;
  return NVML_SUCCESS;
}

static nvmlReturn_t fake_compute_processes(nvmlDevice_t device, unsigned *count, void *infos) {
  (void)device;
  nvmlProcessInfo_v1_t *p = (nvmlProcessInfo_v1_t *)infos;
  if (!p || *count < fake_running_count) {
    *count = fake_running_count;
    return NVML_ERROR_INSUFFICIENT_SIZE;
  }
  for (unsigned i = 0; i < fake_running_count; ++i) {
    p[i].pid = fake_running_pids[i];
    p[i].usedGpuMemory = 0;
  }
  *count = fake_running_count;
  return NVML_SUCCESS;
}

static nvmlReturn_t fake_process_utilization(nvmlDevice_t device, nvmlProcessUtilizationSample_t *samples,
                                             unsigned *count, unsigned long long lastSeen) {
  (void)device;
  (void)lastSeen;
  if (!samples || *count < fake_proc_samples) {
    *count = fake_proc_samples;
    return fake_proc_samples ? NVML_ERROR_INSUFFICIENT_SIZE : NVML_ERROR_NOT_FOUND;
  }
  if (!fake_proc_samples)
    return NVML_ERROR_NOT_FOUND;
  samples[0].pid = fake_proc_pid;
  samples[0].timeStamp = fake_proc_ts;
  samples[0].smUtil = fake_proc_sm;
  samples[0].memUtil = 0;
  samples[0].encUtil = 0;
  samples[0].decUtil = 0;
  *count = fake_proc_samples;
  return NVML_SUCCESS;
}

static const char *fake_error_string(nvmlReturn_t result) {
  (void)result;
  return "Fake error";
}

static void reset_backend_state(void) {
  libnvidia_ml_handle = NULL;
  gpu0_device = (nvmlDevice_t)0x4321;
  last_nvml_return_status = NVML_SUCCESS;
  local_error_string = NULL;
  nvmlErrorString = NULL;
  nvmlDeviceGetUtilizationRates = NULL;
  nvmlDeviceGetTemperature = NULL;
  nvmlDeviceGetClockInfo = NULL;
  nvmlDeviceGetMaxClockInfo = NULL;
  nvmlDeviceGetPowerUsage = NULL;
  nvmlDeviceGetEnforcedPowerLimit = NULL;
  fake_util_status = NVML_SUCCESS;
  fake_temp_status = NVML_SUCCESS;
  fake_clock_status = NVML_SUCCESS;
  fake_power_status = NVML_SUCCESS;
  fake_power_max_status = NVML_SUCCESS;
  fake_util_gpu = 42;
  fake_temp = 74;
  fake_sm = 2340;
  fake_sm_max = 2600;
  fake_graphics = 2400;
  fake_power_mw = 38000;
  fake_power_max_mw = 200000;
  for (unsigned v = 1; v <= 3; ++v) {
    nvmlDeviceGetGraphicsRunningProcesses[v] = NULL;
    nvmlDeviceGetComputeRunningProcesses[v] = NULL;
    nvmlDeviceGetMPSComputeRunningProcesses[v] = NULL;
  }
  nvmlDeviceGetProcessUtilization = NULL;
  last_utilization_timestamp = 0;
  fake_running_count = 0;
  fake_proc_samples = 0;
  fake_proc_ts = 0;
}

static void inject_process_fakes(void) {
  nvmlDeviceGetGraphicsRunningProcesses[1] = fake_graphics_processes;
  nvmlDeviceGetComputeRunningProcesses[1] = fake_compute_processes;
  nvmlDeviceGetProcessUtilization = fake_process_utilization;
}

static void inject_fakes(void) {
  nvmlDeviceGetUtilizationRates = fake_utilization;
  nvmlDeviceGetTemperature = fake_temperature;
  nvmlDeviceGetClockInfo = fake_clock;
  nvmlDeviceGetMaxClockInfo = fake_max_clock;
  nvmlDeviceGetPowerUsage = fake_power;
  nvmlDeviceGetEnforcedPowerLimit = fake_power_limit;
}

static bool test_metric_table(void) {
  CHECK(dgxtrace_metric_by_name("util") != NULL);
  CHECK(strcmp(dgxtrace_metric_by_name("util")->label, "util") == 0);
  CHECK(dgxtrace_metric_by_name("temp") != NULL);
  CHECK(strcmp(dgxtrace_metric_by_name("temp")->label, "temp") == 0);
  CHECK(dgxtrace_metric_by_name("clock") != NULL);
  CHECK(strcmp(dgxtrace_metric_by_name("clock")->label, "sm") == 0);
  CHECK(dgxtrace_metric_by_name("power") != NULL);
  CHECK(strcmp(dgxtrace_metric_by_name("power")->label, "pwr") == 0);
  CHECK(dgxtrace_metric_by_name("bogus") == NULL);
  return true;
}

static bool test_plot_level_index(void) {
  CHECK(plot_level_index(0) == 0);
  CHECK(plot_level_index(7) == 0);
  CHECK(plot_level_index(8) == 1);
  CHECK(plot_level_index(21) == 1);
  CHECK(plot_level_index(22) == 2);
  CHECK(plot_level_index(35) == 2);
  CHECK(plot_level_index(36) == 3);
  CHECK(plot_level_index(49) == 3);
  CHECK(plot_level_index(50) == 4);
  CHECK(plot_level_index(64) == 4);
  CHECK(plot_level_index(65) == 5);
  CHECK(plot_level_index(75) == 5);
  CHECK(plot_level_index(92) == 6);
  CHECK(plot_level_index(93) == 7);
  CHECK(plot_level_index(100) == 7);
  CHECK(plot_level_index(150) == 7);
  CHECK(memcmp(sparkline_ramp[0], (const unsigned char[]){0xE2, 0x96, 0x81}, 3) == 0);
  CHECK(memcmp(sparkline_ramp[7], (const unsigned char[]){0xE2, 0x96, 0x88}, 3) == 0);
  return true;
}

static bool test_plot_populate_data(void) {
  interface_ring_buffer ring;
  interface_alloc_ring_buffer(1, 1, 8, &ring);
  interface_ring_buffer_push(&ring, 0, 0, 10);
  interface_ring_buffer_push(&ring, 0, 0, 20);
  interface_ring_buffer_push(&ring, 0, 0, 30);
  unsigned data[5];
  plot_populate_data(&ring, 0, 5, data);
  CHECK(data[0] == 10);
  CHECK(data[1] == 10);
  CHECK(data[2] == 10);
  CHECK(data[3] == 20);
  CHECK(data[4] == 30);
  for (unsigned v = 4; v <= 10; ++v)
    interface_ring_buffer_push(&ring, 0, 0, v);
  plot_populate_data(&ring, 0, 5, data);
  CHECK(data[0] == 6);
  CHECK(data[1] == 7);
  CHECK(data[2] == 8);
  CHECK(data[3] == 9);
  CHECK(data[4] == 10);
  interface_free_ring_buffer(&ring);
  return true;
}

static bool test_refresh_success(void) {
  reset_backend_state();
  inject_fakes();
  struct gpuinfo_dynamic_info dynamic_info;
  memset(&dynamic_info, 0xFF, sizeof(dynamic_info));
  nvidia_nvml_refresh_dynamic_info(&dynamic_info);
  CHECK(GPUINFO_DYNAMIC_FIELD_VALID(&dynamic_info, gpu_util_rate));
  CHECK(dynamic_info.gpu_util_rate == 42);
  CHECK(GPUINFO_DYNAMIC_FIELD_VALID(&dynamic_info, gpu_temp));
  CHECK(dynamic_info.gpu_temp == 74);
  CHECK(GPUINFO_DYNAMIC_FIELD_VALID(&dynamic_info, sm_clock));
  CHECK(dynamic_info.sm_clock == 2340);
  CHECK(GPUINFO_DYNAMIC_FIELD_VALID(&dynamic_info, sm_clock_max));
  CHECK(dynamic_info.sm_clock_max == 2600);
  CHECK(GPUINFO_DYNAMIC_FIELD_VALID(&dynamic_info, power_draw));
  CHECK(dynamic_info.power_draw == 38000);
  CHECK(GPUINFO_DYNAMIC_FIELD_VALID(&dynamic_info, power_draw_max));
  CHECK(dynamic_info.power_draw_max == 200000);
  return true;
}

static bool test_refresh_failure_invalidates(void) {
  reset_backend_state();
  inject_fakes();
  fake_temp_status = NVML_ERROR_NOT_SUPPORTED;
  fake_power_max_status = NVML_ERROR_NOT_SUPPORTED;
  struct gpuinfo_dynamic_info dynamic_info;
  nvidia_nvml_refresh_dynamic_info(&dynamic_info);
  CHECK(GPUINFO_DYNAMIC_FIELD_VALID(&dynamic_info, gpu_util_rate));
  CHECK(!GPUINFO_DYNAMIC_FIELD_VALID(&dynamic_info, gpu_temp));
  CHECK(GPUINFO_DYNAMIC_FIELD_VALID(&dynamic_info, sm_clock));
  CHECK(GPUINFO_DYNAMIC_FIELD_VALID(&dynamic_info, power_draw));
  CHECK(!GPUINFO_DYNAMIC_FIELD_VALID(&dynamic_info, power_draw_max));
  return true;
}

static bool test_metric_percentage(void) {
  reset_backend_state();
  inject_fakes();
  struct gpuinfo_dynamic_info dynamic_info;
  nvidia_nvml_refresh_dynamic_info(&dynamic_info);
  CHECK(dgxtrace_metric_percentage(&dynamic_info, metric_util) == 42);
  CHECK(dgxtrace_metric_percentage(&dynamic_info, metric_temp) == 74);
  CHECK(dgxtrace_metric_percentage(&dynamic_info, metric_clock) == 90);
  CHECK(dgxtrace_metric_percentage(&dynamic_info, metric_power) == 19);

  fake_temp = 120;
  nvidia_nvml_refresh_dynamic_info(&dynamic_info);
  CHECK(dgxtrace_metric_percentage(&dynamic_info, metric_temp) == 100);

  fake_power_max_status = NVML_ERROR_NOT_SUPPORTED;
  nvidia_nvml_refresh_dynamic_info(&dynamic_info);
  CHECK(dgxtrace_metric_percentage(&dynamic_info, metric_power) == 38);

  fake_clock_status = NVML_ERROR_NOT_SUPPORTED;
  nvidia_nvml_refresh_dynamic_info(&dynamic_info);
  CHECK(dgxtrace_metric_percentage(&dynamic_info, metric_clock) == 0);

  fake_util_status = NVML_ERROR_NOT_SUPPORTED;
  nvidia_nvml_refresh_dynamic_info(&dynamic_info);
  CHECK(dgxtrace_metric_percentage(&dynamic_info, metric_util) == 0);
  return true;
}

static bool test_metric_value(void) {
  reset_backend_state();
  inject_fakes();
  struct gpuinfo_dynamic_info dynamic_info;
  nvidia_nvml_refresh_dynamic_info(&dynamic_info);
  char buffer[32];
  dgxtrace_metric_value(&dynamic_info, metric_util, buffer, sizeof(buffer));
  CHECK(strcmp(buffer, "42%") == 0);
  dgxtrace_metric_value(&dynamic_info, metric_temp, buffer, sizeof(buffer));
  CHECK(strcmp(buffer, "74°C") == 0);
  dgxtrace_metric_value(&dynamic_info, metric_clock, buffer, sizeof(buffer));
  CHECK(strcmp(buffer, "2340 MHz") == 0);
  dgxtrace_metric_value(&dynamic_info, metric_power, buffer, sizeof(buffer));
  CHECK(strcmp(buffer, "38W") == 0);
  CHECK(dgxtrace_utf8_column_count(buffer) == 3);
  CHECK(dgxtrace_utf8_column_count("74°C") == 4);

  fake_util_status = NVML_ERROR_NOT_SUPPORTED;
  fake_temp_status = NVML_ERROR_NOT_SUPPORTED;
  fake_clock_status = NVML_ERROR_NOT_SUPPORTED;
  fake_power_status = NVML_ERROR_NOT_SUPPORTED;
  nvidia_nvml_refresh_dynamic_info(&dynamic_info);
  dgxtrace_metric_value(&dynamic_info, metric_util, buffer, sizeof(buffer));
  CHECK(strcmp(buffer, "--") == 0);
  dgxtrace_metric_value(&dynamic_info, metric_temp, buffer, sizeof(buffer));
  CHECK(strcmp(buffer, "--") == 0);
  dgxtrace_metric_value(&dynamic_info, metric_clock, buffer, sizeof(buffer));
  CHECK(strcmp(buffer, "--") == 0);
  dgxtrace_metric_value(&dynamic_info, metric_power, buffer, sizeof(buffer));
  CHECK(strcmp(buffer, "--") == 0);
  return true;
}

static bool test_invalid_sample_stored_as_zero(void) {
  interface_ring_buffer ring;
  interface_alloc_ring_buffer(1, metric_count, 16, &ring);
  reset_backend_state();
  inject_fakes();
  fake_util_status = NVML_ERROR_NOT_SUPPORTED;
  struct gpuinfo_dynamic_info dynamic_info;
  nvidia_nvml_refresh_dynamic_info(&dynamic_info);
  interface_ring_buffer_push(&ring, 0, metric_util, dgxtrace_metric_percentage(&dynamic_info, metric_util));
  CHECK(interface_ring_buffer_data_stored(&ring, 0, metric_util) == 1);
  CHECK(interface_ring_buffer_get(&ring, 0, metric_util, 0) == 0);
  interface_free_ring_buffer(&ring);
  return true;
}

static bool test_last_error_string(void) {
  reset_backend_state();
  CHECK(strcmp(nvidia_nvml_last_error_string(),
               "An unanticipated error occurred while accessing NVIDIA GPU "
               "information\n") == 0);
  libnvidia_ml_handle = (void *)1;
  nvmlErrorString = fake_error_string;
  last_nvml_return_status = NVML_ERROR_NO_PERMISSION;
  CHECK(strcmp(nvidia_nvml_last_error_string(), "Fake error") == 0);
  local_error_string = "Local error";
  CHECK(strcmp(nvidia_nvml_last_error_string(), "Local error") == 0);
  return true;
}

static bool test_process_merge(void) {
  struct gpuinfo_dynamic_info dynamic_info;

  reset_backend_state();
  inject_fakes();
  inject_process_fakes();

  fake_util_gpu = 0;
  fake_running_pids[0] = 4242;
  fake_running_count = 1;
  fake_proc_pid = 4242;
  fake_proc_sm = 75;
  fake_proc_ts = 1000;
  fake_proc_samples = 1;
  nvidia_nvml_refresh_dynamic_info(&dynamic_info);
  nvidia_nvml_process_merge(&dynamic_info);
  CHECK(GPUINFO_DYNAMIC_FIELD_VALID(&dynamic_info, gpu_util_rate));
  CHECK(dynamic_info.gpu_util_rate == 75);

  last_utilization_timestamp = 0;
  fake_util_gpu = 90;
  nvidia_nvml_refresh_dynamic_info(&dynamic_info);
  nvidia_nvml_process_merge(&dynamic_info);
  CHECK(dynamic_info.gpu_util_rate == 90);

  last_utilization_timestamp = 0;
  fake_util_status = NVML_ERROR_NOT_SUPPORTED;
  nvidia_nvml_refresh_dynamic_info(&dynamic_info);
  nvidia_nvml_process_merge(&dynamic_info);
  CHECK(GPUINFO_DYNAMIC_FIELD_VALID(&dynamic_info, gpu_util_rate));
  CHECK(dynamic_info.gpu_util_rate == 75);

  last_utilization_timestamp = 0;
  fake_util_status = NVML_SUCCESS;
  fake_util_gpu = 30;
  fake_running_count = 0;
  fake_proc_samples = 0;
  nvidia_nvml_refresh_dynamic_info(&dynamic_info);
  nvidia_nvml_process_merge(&dynamic_info);
  CHECK(GPUINFO_DYNAMIC_FIELD_VALID(&dynamic_info, gpu_util_rate));
  CHECK(dynamic_info.gpu_util_rate == 30);

  last_utilization_timestamp = 0;
  fake_running_count = 1;
  fake_proc_samples = 1;
  fake_proc_ts = 0;
  nvidia_nvml_refresh_dynamic_info(&dynamic_info);
  nvidia_nvml_process_merge(&dynamic_info);
  CHECK(dynamic_info.gpu_util_rate == 30);

  last_utilization_timestamp = 0;
  fake_util_gpu = 0;
  fake_proc_ts = 1000;
  fake_running_pids[1] = 4242;
  fake_running_count = 2;
  nvidia_nvml_refresh_dynamic_info(&dynamic_info);
  nvidia_nvml_process_merge(&dynamic_info);
  CHECK(dynamic_info.gpu_util_rate == 75);
  return true;
}

static bool test_heat_color_index(void) {
  CHECK(heat_color_index(0) == heat_color_blue);
  CHECK(heat_color_index(14) == heat_color_blue);
  CHECK(heat_color_index(15) == heat_color_bright_cyan);
  CHECK(heat_color_index(29) == heat_color_bright_cyan);
  CHECK(heat_color_index(30) == heat_color_cyan);
  CHECK(heat_color_index(43) == heat_color_cyan);
  CHECK(heat_color_index(44) == heat_color_bright_magenta);
  CHECK(heat_color_index(57) == heat_color_bright_magenta);
  CHECK(heat_color_index(58) == heat_color_magenta);
  CHECK(heat_color_index(71) == heat_color_magenta);
  CHECK(heat_color_index(72) == heat_color_red);
  CHECK(heat_color_index(85) == heat_color_red);
  CHECK(heat_color_index(86) == heat_color_bright_red);
  CHECK(heat_color_index(100) == heat_color_bright_red);
  CHECK(heat_color_index(150) == heat_color_bright_red);
  return true;
}

static bool test_bar_ramp(void) {
  CHECK(memcmp(sparkline_ramp_bar[0], (const unsigned char[]){0xE2, 0x96, 0x8F}, 3) == 0);
  CHECK(memcmp(sparkline_ramp_bar[1], (const unsigned char[]){0xE2, 0x96, 0x8E}, 3) == 0);
  CHECK(memcmp(sparkline_ramp_bar[4], (const unsigned char[]){0xE2, 0x96, 0x8B}, 3) == 0);
  CHECK(memcmp(sparkline_ramp_bar[6], (const unsigned char[]){0xE2, 0x96, 0x89}, 3) == 0);
  CHECK(memcmp(sparkline_ramp_bar[7], (const unsigned char[]){0xE2, 0x96, 0x88}, 3) == 0);
  CHECK(memcmp(sparkline_glyph_mode(true, 0), sparkline_ramp_bar[0], 3) == 0);
  CHECK(memcmp(sparkline_glyph_mode(false, 0), sparkline_ramp[0], 3) == 0);
  return true;
}

static bool test_dash_math(void) {
  CHECK(dash_mem_bar_fill(100, 0, 10) == 0);
  CHECK(dash_mem_bar_fill(100, 10, 10) == 1);
  CHECK(dash_mem_bar_fill(100, 50, 10) == 5);
  CHECK(dash_mem_bar_fill(100, 100, 10) == 10);
  CHECK(dash_mem_bar_fill(100, 200, 10) == 10);
  CHECK(dash_mem_bar_fill(0, 50, 10) == 0);
  CHECK(dash_mem_bar_fill(100, 50, 0) == 0);
  CHECK(dash_mem_bar_fill(1000, 250, 7) == 2);
  CHECK(dash_gib_round(107374182400ULL) == 100);
  CHECK(dash_gib_round(130338278912ULL) == 121);
  CHECK(dash_gib_round(131072000000ULL) == 122);
  CHECK(dash_gib_round(0) == 0);
  return true;
}

static bool test_gpu_clock_speed(void) {
  struct gpuinfo_dynamic_info dynamic_info;

  reset_backend_state();
  inject_fakes();
  fake_graphics = 2400;
  fake_sm = 2340;
  nvidia_nvml_refresh_dynamic_info(&dynamic_info);
  CHECK(GPUINFO_DYNAMIC_FIELD_VALID(&dynamic_info, gpu_clock_speed));
  CHECK(dynamic_info.gpu_clock_speed == 2400);

  last_nvml_return_status = NVML_SUCCESS;
  fake_sm = 2500;
  nvidia_nvml_refresh_dynamic_info(&dynamic_info);
  CHECK(dynamic_info.gpu_clock_speed == 2500);

  reset_backend_state();
  inject_fakes();
  fake_clock_status = NVML_ERROR_NOT_SUPPORTED;
  nvidia_nvml_refresh_dynamic_info(&dynamic_info);
  CHECK(!GPUINFO_DYNAMIC_FIELD_VALID(&dynamic_info, gpu_clock_speed));
  return true;
}

static bool test_meminfo_parse(void) {
  unsigned long long total = 0, free_bytes = 0;
  const char *meminfo = "MemTotal:       125829120 kB\n"
                        "MemFree:         10000000 kB\n"
                        "MemAvailable:     19327354 kB\n"
                        "Buffers:           10000 kB\n";
  CHECK(nvidia_nvml_parse_meminfo(meminfo, &total, &free_bytes));
  CHECK(total == 125829120ULL * 1024);
  CHECK(free_bytes == 19327354ULL * 1024);

  CHECK(!nvidia_nvml_parse_meminfo("MemTotal: 125829120 kB\n", &total, &free_bytes));
  CHECK(!nvidia_nvml_parse_meminfo("MemAvailable: 19327354 kB\n", &total, &free_bytes));
  CHECK(!nvidia_nvml_parse_meminfo("MemTotal: 0 kB\nMemAvailable: 100 kB\n", &total, &free_bytes));

  unsigned long long clamped_total = 0, clamped_free = 0;
  CHECK(nvidia_nvml_parse_meminfo("MemTotal: 1000 kB\nMemAvailable: 900000 kB\n", &clamped_total,
                                  &clamped_free));
  CHECK(clamped_total == 1000ULL * 1024);
  CHECK(clamped_free == 1000ULL * 1024);
  return true;
}

static bool test_memory_display(void) {
  struct gpuinfo_dynamic_info info;
  memset(&info, 0, sizeof(info));

  struct nvidia_memory_display display = nvidia_nvml_memory_display(&info);
  CHECK(!display.valid);

  SET_GPUINFO_DYNAMIC(&info, system_total_memory, 128ULL * 1024 * 1024 * 1024);
  SET_GPUINFO_DYNAMIC(&info, system_free_memory, 20ULL * 1024 * 1024 * 1024);
  display = nvidia_nvml_memory_display(&info);
  CHECK(display.valid);
  CHECK(display.total == 128ULL * 1024 * 1024 * 1024);
  CHECK(display.used == 108ULL * 1024 * 1024 * 1024);

  SET_GPUINFO_DYNAMIC(&info, total_memory, 100ULL * 1024 * 1024 * 1024);
  SET_GPUINFO_DYNAMIC(&info, used_memory, 50ULL * 1024 * 1024 * 1024);
  display = nvidia_nvml_memory_display(&info);
  CHECK(display.valid);
  CHECK(display.total == 100ULL * 1024 * 1024 * 1024);
  CHECK(display.used == 50ULL * 1024 * 1024 * 1024);

  memset(&info, 0, sizeof(info));
  SET_GPUINFO_DYNAMIC(&info, system_free_memory, 20ULL);
  SET_GPUINFO_DYNAMIC(&info, system_total_memory, 10ULL);
  display = nvidia_nvml_memory_display(&info);
  CHECK(!display.valid);
  return true;
}

static bool test_ring_wrap_around(void) {
  interface_ring_buffer ring;
  interface_alloc_ring_buffer(1, 1, 4, &ring);
  CHECK(interface_ring_buffer_data_stored(&ring, 0, 0) == 0);
  interface_ring_buffer_push(&ring, 0, 0, 1);
  CHECK(interface_ring_buffer_data_stored(&ring, 0, 0) == 1);
  CHECK(interface_ring_buffer_get(&ring, 0, 0, 0) == 1);
  interface_ring_buffer_push(&ring, 0, 0, 2);
  CHECK(interface_ring_buffer_data_stored(&ring, 0, 0) == 2);
  CHECK(interface_ring_buffer_get(&ring, 0, 0, 0) == 1);
  CHECK(interface_ring_buffer_get(&ring, 0, 0, 1) == 2);
  interface_ring_buffer_push(&ring, 0, 0, 3);
  CHECK(interface_ring_buffer_data_stored(&ring, 0, 0) == 3);
  CHECK(interface_ring_buffer_get(&ring, 0, 0, 0) == 1);
  CHECK(interface_ring_buffer_get(&ring, 0, 0, 2) == 3);
  interface_ring_buffer_push(&ring, 0, 0, 4);
  CHECK(interface_ring_buffer_data_stored(&ring, 0, 0) == 3);
  CHECK(interface_ring_buffer_get(&ring, 0, 0, 0) == 2);
  CHECK(interface_ring_buffer_get(&ring, 0, 0, 2) == 4);
  interface_ring_buffer_push(&ring, 0, 0, 5);
  CHECK(interface_ring_buffer_data_stored(&ring, 0, 0) == 3);
  CHECK(interface_ring_buffer_get(&ring, 0, 0, 0) == 3);
  CHECK(interface_ring_buffer_get(&ring, 0, 0, 2) == 5);
  interface_ring_buffer_empty(&ring, 0);
  CHECK(interface_ring_buffer_data_stored(&ring, 0, 0) == 0);
  interface_free_ring_buffer(&ring);
  return true;
}

int main(void) {
  bool ok = true;
  if (test_metric_table())
    printf("test_metric_table: ok\n");
  else
    ok = false;
  if (test_plot_level_index())
    printf("test_plot_level_index: ok\n");
  else
    ok = false;
  if (test_plot_populate_data())
    printf("test_plot_populate_data: ok\n");
  else
    ok = false;
  if (test_refresh_success())
    printf("test_refresh_success: ok\n");
  else
    ok = false;
  if (test_refresh_failure_invalidates())
    printf("test_refresh_failure_invalidates: ok\n");
  else
    ok = false;
  if (test_metric_percentage())
    printf("test_metric_percentage: ok\n");
  else
    ok = false;
  if (test_metric_value())
    printf("test_metric_value: ok\n");
  else
    ok = false;
  if (test_invalid_sample_stored_as_zero())
    printf("test_invalid_sample_stored_as_zero: ok\n");
  else
    ok = false;
  if (test_last_error_string())
    printf("test_last_error_string: ok\n");
  else
    ok = false;
  if (test_process_merge())
    printf("test_process_merge: ok\n");
  else
    ok = false;
  if (test_heat_color_index())
    printf("test_heat_color_index: ok\n");
  else
    ok = false;
  if (test_bar_ramp())
    printf("test_bar_ramp: ok\n");
  else
    ok = false;
  if (test_dash_math())
    printf("test_dash_math: ok\n");
  else
    ok = false;
  if (test_gpu_clock_speed())
    printf("test_gpu_clock_speed: ok\n");
  else
    ok = false;
  if (test_meminfo_parse())
    printf("test_meminfo_parse: ok\n");
  else
    ok = false;
  if (test_memory_display())
    printf("test_memory_display: ok\n");
  else
    ok = false;
  if (test_ring_wrap_around())
    printf("test_ring_wrap_around: ok\n");
  else
    ok = false;
  if (!ok) {
    fprintf(stderr, "dgxtraceTests: FAIL\n");
    return EXIT_FAILURE;
  }
  printf("dgxtraceTests: all ok\n");
  return EXIT_SUCCESS;
}
