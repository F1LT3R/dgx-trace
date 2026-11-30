#ifndef DGXTRACE_METRICS_H__
#define DGXTRACE_METRICS_H__

#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>

#include "nvidia_nvml.h"

enum dgxtrace_metric {
  metric_util = 0,
  metric_temp,
  metric_clock,
  metric_power,
  metric_count,
};

struct dgxtrace_metric_def {
  const char *cli_name;
  const char *label;
};

static const struct dgxtrace_metric_def dgxtrace_metrics[metric_count] = {
    {.cli_name = "util", .label = "util"},
    {.cli_name = "temp", .label = "temp"},
    {.cli_name = "clock", .label = "sm"},
    {.cli_name = "power", .label = "pwr"},
};

static const struct dgxtrace_metric_def *dgxtrace_metric_by_name(const char *name) {
  for (unsigned i = 0; i < metric_count; ++i) {
    if (strcmp(dgxtrace_metrics[i].cli_name, name) == 0)
      return &dgxtrace_metrics[i];
  }
  return NULL;
}

static unsigned dgxtrace_metric_percentage(const struct gpuinfo_dynamic_info *info, unsigned metric) {
  unsigned value = 0;
  switch (metric) {
  case metric_util:
    if (GPUINFO_DYNAMIC_FIELD_VALID(info, gpu_util_rate))
      value = info->gpu_util_rate;
    break;
  case metric_temp:
    if (GPUINFO_DYNAMIC_FIELD_VALID(info, gpu_temp))
      value = info->gpu_temp > 100 ? 100u : info->gpu_temp;
    break;
  case metric_clock:
    if (GPUINFO_DYNAMIC_FIELD_VALID(info, sm_clock) && GPUINFO_DYNAMIC_FIELD_VALID(info, sm_clock_max) &&
        info->sm_clock_max > 0)
      value = info->sm_clock * 100 / info->sm_clock_max;
    break;
  case metric_power:
    if (GPUINFO_DYNAMIC_FIELD_VALID(info, power_draw)) {
      if (GPUINFO_DYNAMIC_FIELD_VALID(info, power_draw_max) && info->power_draw_max > 0)
        value = info->power_draw * 100 / info->power_draw_max;
      else
        value = info->power_draw / 1000;
    }
    break;
  default:
    break;
  }
  if (value > 100)
    value = 100;
  return value;
}

static void dgxtrace_metric_value(const struct gpuinfo_dynamic_info *info, unsigned metric, char *buffer,
                                  size_t buffer_size) {
  switch (metric) {
  case metric_util:
    if (GPUINFO_DYNAMIC_FIELD_VALID(info, gpu_util_rate))
      snprintf(buffer, buffer_size, "%u%%", info->gpu_util_rate);
    else
      snprintf(buffer, buffer_size, "--");
    break;
  case metric_temp:
    if (GPUINFO_DYNAMIC_FIELD_VALID(info, gpu_temp))
      snprintf(buffer, buffer_size, "%u°C", info->gpu_temp);
    else
      snprintf(buffer, buffer_size, "--");
    break;
  case metric_clock:
    if (GPUINFO_DYNAMIC_FIELD_VALID(info, sm_clock))
      snprintf(buffer, buffer_size, "%u MHz", info->sm_clock);
    else
      snprintf(buffer, buffer_size, "--");
    break;
  case metric_power:
    if (GPUINFO_DYNAMIC_FIELD_VALID(info, power_draw))
      snprintf(buffer, buffer_size, "%uW", info->power_draw / 1000);
    else
      snprintf(buffer, buffer_size, "--");
    break;
  default:
    snprintf(buffer, buffer_size, "--");
    break;
  }
}

static unsigned dgxtrace_utf8_column_count(const char *text) {
  unsigned cols = 0;
  for (const unsigned char *p = (const unsigned char *)text; *p != 0; ++p) {
    if (*p < 0x80) {
      ++cols;
    } else if ((*p & 0xC0) != 0x80) {
      ++cols;
      while (*(p + 1) != 0 && (*(p + 1) & 0xC0) == 0x80)
        ++p;
    }
  }
  return cols;
}

#endif // DGXTRACE_METRICS_H__
