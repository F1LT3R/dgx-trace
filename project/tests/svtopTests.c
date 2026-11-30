#include "../nvidia_nvml.c"
#include "../sparkline.h"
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

static nvmlReturn_t fake_utilization(nvmlDevice_t device, nvmlUtilization_t *value) {
  (void)device;
  value->gpu = fake_util_gpu;
  value->memory = 0;
  return fake_util_status;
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
  fake_util_status = NVML_SUCCESS;
  fake_util_gpu = 42;
}

static bool test_ramp_mapping(void) {
  CHECK(sparkline_util_ramp_index(0) == 0);
  CHECK(sparkline_util_ramp_index(12) == 0);
  CHECK(sparkline_util_ramp_index(13) == 1);
  CHECK(sparkline_util_ramp_index(24) == 1);
  CHECK(sparkline_util_ramp_index(25) == 2);
  CHECK(sparkline_util_ramp_index(37) == 2);
  CHECK(sparkline_util_ramp_index(38) == 3);
  CHECK(sparkline_util_ramp_index(49) == 3);
  CHECK(sparkline_util_ramp_index(50) == 4);
  CHECK(sparkline_util_ramp_index(62) == 4);
  CHECK(sparkline_util_ramp_index(63) == 5);
  CHECK(sparkline_util_ramp_index(74) == 5);
  CHECK(sparkline_util_ramp_index(75) == 6);
  CHECK(sparkline_util_ramp_index(87) == 6);
  CHECK(sparkline_util_ramp_index(88) == 7);
  CHECK(sparkline_util_ramp_index(99) == 7);
  CHECK(sparkline_util_ramp_index(100) == 7);
  CHECK(sparkline_util_ramp_index(150) == 7);
  CHECK(memcmp(sparkline_ramp[0], (const unsigned char[]){0xE2, 0x94, 0x81}, 3) == 0);
  CHECK(memcmp(sparkline_ramp[7], (const unsigned char[]){0xE2, 0x96, 0x88}, 3) == 0);
  return true;
}

static bool test_refresh_success(void) {
  reset_backend_state();
  nvmlDeviceGetUtilizationRates = fake_utilization;
  struct gpuinfo_dynamic_info dynamic_info;
  memset(&dynamic_info, 0xFF, sizeof(dynamic_info));
  nvidia_nvml_refresh_dynamic_info(&dynamic_info);
  CHECK(GPUINFO_DYNAMIC_FIELD_VALID(&dynamic_info, gpu_util_rate));
  CHECK(dynamic_info.gpu_util_rate == 42);
  return true;
}

static bool test_refresh_failure_invalidates(void) {
  reset_backend_state();
  nvmlDeviceGetUtilizationRates = fake_utilization;
  struct gpuinfo_dynamic_info dynamic_info;
  nvidia_nvml_refresh_dynamic_info(&dynamic_info);
  CHECK(GPUINFO_DYNAMIC_FIELD_VALID(&dynamic_info, gpu_util_rate));
  CHECK(dynamic_info.gpu_util_rate == 42);
  fake_util_status = NVML_ERROR_NOT_SUPPORTED;
  nvidia_nvml_refresh_dynamic_info(&dynamic_info);
  CHECK(!GPUINFO_DYNAMIC_FIELD_VALID(&dynamic_info, gpu_util_rate));
  return true;
}

static bool test_invalid_sample_stored_as_zero(void) {
  interface_ring_buffer ring;
  interface_alloc_ring_buffer(1, 1, 16, &ring);
  reset_backend_state();
  nvmlDeviceGetUtilizationRates = fake_utilization;
  fake_util_status = NVML_ERROR_NOT_SUPPORTED;
  struct gpuinfo_dynamic_info dynamic_info;
  nvidia_nvml_refresh_dynamic_info(&dynamic_info);
  unsigned data_val = 0;
  if (GPUINFO_DYNAMIC_FIELD_VALID(&dynamic_info, gpu_util_rate))
    data_val = dynamic_info.gpu_util_rate;
  interface_ring_buffer_push(&ring, 0, 0, data_val);
  CHECK(interface_ring_buffer_data_stored(&ring, 0, 0) == 1);
  CHECK(interface_ring_buffer_get(&ring, 0, 0, 0) == 0);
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
  if (test_ramp_mapping())
    printf("test_ramp_mapping: ok\n");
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
  if (test_invalid_sample_stored_as_zero())
    printf("test_invalid_sample_stored_as_zero: ok\n");
  else
    ok = false;
  if (test_last_error_string())
    printf("test_last_error_string: ok\n");
  else
    ok = false;
  if (test_ring_wrap_around())
    printf("test_ring_wrap_around: ok\n");
  else
    ok = false;
  if (!ok) {
    fprintf(stderr, "svtopTests: FAIL\n");
    return EXIT_FAILURE;
  }
  printf("svtopTests: all ok\n");
  return EXIT_SUCCESS;
}
