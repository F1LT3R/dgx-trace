# dgxtrace

dgxtrace is a single-purpose GPU monitor for the NVIDIA DGX Spark. It traces GPU 0 metrics as full-terminal-width character sparklines — nothing else is printed.

By default each metric is just its sparkline (the sparkline-only view), one line per metric, full width:

```
$ dgxtrace --all
▁▁▁▂▂▂▃▃▃▃▃▃▄▄▄▅▅▅▅▅▆▆▇▇▇▇██▇▇▇▆▆▅▅▄▄▃▃▂▂▁▁
▁▁▁▂▂▂▂▂▂▃▃▃▃▃▃▃▃▃▃▃▄▄▄▄▄▄▄▄▄▄▄▄▄▄▄▄▄▄▄▄▄▄▄▄
▁▁▁▁▁▁▁▁▁▁▁▁▁▂▂▂▂▂▂▂▂▂▃▃▃▃▃▃▃▃▃▃▃▃▃▃▃▃▃▃▃▃▃▃
▁▁▁▁▁▁▁▁▁▁▁▁▁▁▁▁▁▁▁▁▁▁▁▁▁▁▁▁▁▁▁▁▁▁▁▁▁▁▁▁▁▁▁▁
```

With `--labels`, each line carries a label and the current value:

```
$ dgxtrace util temp --labels
util    ▁▁▁▂▂▂▃▃▃▃▃▃▄▄▄▅▅▅▅▅▆▆▇▇▇▇██▇▇▇▆▆▅▅▄▄▃▃▂▂▁▁  97%
temp    ▁▁▁▂▂▂▂▂▂▃▃▃▃▃▃▃▃▃▃▃▄▄▄▄▄▄▄▄▄▄▄▄▄▄▄▄▄▄▄▄  74°C
```

## Metrics

| arg | label | source (NVML) | sparkline scale | value |
|---|---|---|---|---|
| `util` | `util` | `nvmlDeviceGetUtilizationRates` → `.gpu` | 0–100 % | `97%` |
| `temp` | `temp` | `nvmlDeviceGetTemperature` (`NVML_TEMPERATURE_GPU`) | 0–100 °C (nvtop plots temperature on the 0–100 scale) | `74°C` |
| `clock` | `sm` | `nvmlDeviceGetClockInfo` (`NVML_CLOCK_SM`) | `sm_clock * 100 / sm_clock_max` (nvtop's clock-plot scaling) | `2340 MHz` |
| `power` | `pwr` | `nvmlDeviceGetPowerUsage` (mW) | percent of `nvmlDeviceGetEnforcedPowerLimit` when available, else whole watts on the 0–100 scale (nvtop's no-limit fallback) | `38W` |

Selection:

```
dgxtrace                 # all metrics (default, like nvtop's default view)
dgxtrace --all           # all metrics
dgxtrace util temp       # just these, in this order
dgxtrace power --labels  # labels + value for one metric
```

## Sparkline

- One character column = one poll sample. Each line spans the **full character width** of the terminal; the newest sample is at the right edge and the history scrolls left, one column per poll. In label mode the sparkline fills the space between the label prelude and the value, so every line still ends exactly at the terminal edge.
- The 8-character ramp is the eighths-block family (the same 1/8-block precision nvtop's graphical meters use internally). Level mapping is nvtop's own `data_level` math (pulled verbatim from `plot.c`) projected onto 8 levels — a value maps to the nearest of 8 levels (rounding, like nvtop's `round(data/increment)`), so the bands are ~12.5% wide with the midpoints at the boundaries:

  | ramp position | glyph | utilization band |
  |---|---|---|
  | 1 | `▁` | 0–7 % |
  | 2 | `▂` | 8–21 % |
  | 3 | `▃` | 22–35 % |
  | 4 | `▄` | 36–49 % |
  | 5 | `▅` | 50–64 % |
  | 6 | `▆` | 65–78 % |
  | 7 | `▇` | 79–92 % |
  | 8 | `█` | 93–100 % |

- When the history is shorter than the line (start-up), the oldest available sample repeats across the remaining left columns, exactly like nvtop's plot renderer repeats its oldest sample beyond the stored history.
- A failed NVML read stores a `0` sample for that metric (nvtop's `save_current_data_to_ring` semantics for an invalid field), so a transient hiccup shows as a dip, not a freeze. In label mode an invalid current value shows `--`.
- Terminal width is re-read on `SIGWINCH`/`SIGCONT` (nvtop's resize handling); lines are redrawn in place (cursor hidden, autowrap off, `ICANON`/`ECHO` disabled while running, all restored on exit). When stdout is not a terminal, each line is newline-terminated for scripting.
- Requires a UTF-8 locale (exits with an error message otherwise).

## nvtop methodology

dgxtrace is derived from [nvtop](https://github.com/Syllo/nvtop) (commit `a174eb9`) and keeps its sampling, polling, and device-reading methodology; only the output differs (sparkline lines instead of the full TUI).

| nvtop source | dgxtrace file | what it provides |
|---|---|---|
| `src/extract_gpuinfo_nvidia.c` | `nvidia_nvml.c` | NVML loading: `dlopen("libnvidia-ml.so.1")` → fallback `libnvidia-ml.so`, `dlsym` of entry points with the v2-suffix fallbacks, `nvmlInit`, device enumeration via `nvmlDeviceGetCount`/`nvmlDeviceGetHandleByIndex`, per-refresh `RESET_ALL` valid-bit reset then the NVML reads — `nvmlDeviceGetClockInfo`/`nvmlDeviceGetMaxClockInfo` (SM domain, plus nvtop's max-of-SM-and-graphics `gpu_clock_speed`), `nvmlDeviceGetUtilizationRates`, `nvmlDeviceGetTemperature` (`NVML_TEMPERATURE_GPU`), `nvmlDeviceGetPowerUsage`, `nvmlDeviceGetEnforcedPowerLimit`, `nvmlDeviceGetMemoryInfo` (v2→v1 fallback for the dashboard header) — each setting its `SET_GPUINFO_DYNAMIC` valid bit, with error reporting via `last_nvml_return_status` + `nvmlErrorString` |
| `include/nvtop/extract_gpuinfo_common.h` | `nvidia_nvml.h` | the `IS_VALID`/`SET_VALID`/`SET_VALUE` valid-bit macros and the `gpuinfo_dynamic_info` field-validity pattern (nvtop's field names: `gpu_util_rate`, `gpu_temp`, `power_draw`, `power_draw_max`), reduced to the fields dgxtrace traces |
| `include/nvtop/interface_ring_buffer.h` + `src/interface_ring_buffer.c` | `interface_ring_buffer.h` / `interface_ring_buffer.c` | the sample-history ring buffer, pulled verbatim (`push`/`get`/`data_stored`/`empty`), one device × one slot per metric |
| `src/interface.c` (`save_current_data_to_ring`) | `metrics.h` | the per-metric 0–100 plot scaling (temperature clamped at 100, clock as percent of max clock, power as percent of enforced limit or whole watts without a limit, invalid samples stored as 0) plus the value formatting |
| `src/plot.c` + `src/interface.c` (`populate_plot_data_from_ring_buffer`) | `plot.c` / `plot.h` | the plot level math (`plot_clamp_percentage`, `data_level` — nearest-rounding of a percentage to a row) and the ring→plot copy (newest at the right edge; the oldest sample repeats across the remaining columns when the history is shorter than the axis — nvtop's braille-renderer behavior), projected onto the 8-level ramp |
| `src/extract_gpuinfo_nvidia.c` (`gpuinfo_nvidia_get_running_processes`, `gpuinfo_nvidia_get_process_utilization`) + `src/extract_gpuinfo.c` (`gpuinfo_fix_dynamic_info_from_process_info`) | `nvidia_nvml.c` | the per-process side of the sampling pipeline: running-process queries (`nvmlDeviceGetGraphicsRunningProcesses` / `GetComputeRunningProcesses` / `GetMPSComputeRunningProcesses`, v3→v1 fallback, buffer growth, PID de-duplication), the per-tick `nvmlDeviceGetProcessUtilization` query with its timestamp window (only samples newer than the last-seen timestamp, bug-#110 consistency filters, idle processes marked 0), and the `gpu_util_rate` merge: stored value = `max(device NVML read, Σ per-process utilization)` clamped at 100, device read used when no process data exists |
| `src/nvtop.c` | `dgxtrace.c` | the main loop and CLI: `setlocale(LC_CTYPE, "")` first, the `-d` delay option (tenths of a second, clamped to 100–99900 ms exactly like nvtop, default 1000 ms — nvtop's interactive default), `SIGINT`/`SIGQUIT` → quit, `SIGWINCH`/`SIGCONT` → re-measure the terminal, the sample → push-to-ring → draw tick order, the `nanosleep` per-tick sleep (nvtop's snapshot-loop sleep block), and the `"No GPU to monitor.\n"` no-device message |

Two deliberate deviations from the pulled code, both fixes for latent bugs that nvtop never triggers because it never prints the affected strings:

1. `nvidia_nvml.c` copies NVML/dlopen error messages into its own buffer. nvtop keeps raw pointers into the dylib's `nvmlErrorString` result / `dlerror` buffer, which dangle after the `dlclose`/next `dlopen` in the init-error path.
2. `nvidia_nvml.c` stops trying the second library name when the first library loaded but `nvmlInit` refused (the driver is present and broken; the unversioned name resolves to the same driver). nvtop would try both and the second `dlopen` failure would overwrite the informative error string.

Everything else — including the ring buffer's exact wrap semantics (it holds at most `buffer_size - 1` samples) — is nvtop's behavior as-is.

## Data path — what one drawn column actually is

Rendering is a 1:1 mapping. Each column is a pure function of its own sample: ring → `plot_populate_data` (nvtop's ring→plot copy, newest at the right edge, oldest sample repeated when history is shorter than the line) → `data_level`/`plot_level_index` (nvtop's `plot.c` level math, nearest-rounding) → ramp glyph. There is no interpolation between samples and no axis- or time-dependent adjustment anywhere in the graphing code — the stepping you see in nvtop is not drawn, it is sampled.

The value that gets sampled is the merged one, and that is what produces the stair-step wind-down. In nvtop's main loop, between the NVML refresh and the ring push, `gpuinfo_fix_dynamic_info_from_process_info` rewrites `gpu_util_rate`: for NVIDIA (the backend never sets `gpu_util_rate_measured`) the stored/plotted value becomes `max(device NVML read, Σ per-process utilization)` clamped to 100, where the per-process figures come from `nvmlDeviceGetProcessUtilization` with its own timestamp-based sample window. Process-level utilization lingers while a process winds down (final kernels, teardown, sync) even after the device-level kernel-time fraction has already hit zero — so the plot steps down through intermediate levels over several ticks, while a device-read-only reader bottoms out in one tick.

dgxtrace plots the merged value — nvtop's main-loop order (device refresh → process refresh + merge → ring push) is kept, so the ring stores exactly what nvtop's plot would store. The process-merge pull skips only what is not needed for the merged utilization: process names/types/memory (display-table and memory-merge concerns) and MIG tracking (on a MIG-partitioned device the unsupported process-utilization query fails, the merge falls back to the device read, and the result equals nvtop's post-failure behavior).

One more variable outside both renderers, kept on purpose: `nvmlDeviceGetUtilizationRates` returns the fraction of the period since *that client's* previous call — dgxtrace and nvtop running side by side keep independent sample windows, so even the same signal's transition can land one sample apart in the two histories.

## Building

```
make
```

Produces `./dgxtrace` (plain C, no dependencies beyond libc/dl). Build and test on Linux (DGX Spark) or macOS (development); the NVML side is driver-only, so macOS is a development platform, not a target.

## Running

```
./dgxtrace                 # all metrics, sparklines only, 1000 ms polling
./dgxtrace util --labels   # one metric with label and value
./dgxtrace --dash          # dashboard view (header + util + pwr)
./dgxtrace --dash --bar --color   # dashboard, vertical-bar ramp, cool-to-hot colors
./dgxtrace -d 5            # 0.5 s polling (tenths of a second, nvtop semantics)
./dgxtrace -d 1000         # capped at 99.9 s
./dgxtrace -v              # version
./dgxtrace -h              # help
```

Ctrl+C (or SIGQUIT) quits. With no NVIDIA driver or no GPU, dgxtrace prints an error (or `No GPU to monitor.`) and exits, mirroring nvtop.

### Dashboard view (`--dash`)

```
<hostname> | 53°C | 2398 MHz | ██████████████▁▁▁▁ 100 Gb
util ▁▂▃▄▅▆▇██▇▆▅▄▃▂▁▁▂▃▄▅▆▇██▇▆▅▄▃▂▁▁▂▃▄▅▆▇██▇▆▅▄▃ 95%
pwr  ▏▎▍▌▋▊▉██▉▊▋▌▍▎▏▎▍▌▋▊▉██▉▊▋▌▍▎▏▎▍▌▋▊▉██▉▊▋▌▍▎▏ 36W
```

- Header: `<hostname> | <temp>°C | <mhz> MHz | <memory-bar> <mem> Gb`. The temperature is the GPU sensor (`NVML_TEMPERATURE_GPU`), the clock is nvtop's `gpu_clock_speed` (max of the SM and graphics clock domains). The memory figures use nvtop's source selection: the NVML framebuffer counters (`nvmlDeviceGetMemoryInfo`, v2 with v1 fallback) on dedicated GPUs, and on shared-memory SoCs (GB10/DGX Spark, where NVML reports NOT_SUPPORTED or zero total) the system RAM from `/proc/meminfo` (`MemTotal`/`MemAvailable`, `used = total - available`) — the same source nvtop's `MEM[...]` meter uses on the Spark.
- `<mem>` is the **used** memory rounded to the nearest GiB (the filled side of nvtop's `used/total`).
- The memory bar is a two-state progress bar for how full the memory is: filled `█` cells = `round(used/total × width)`, the rest `▁`. It is the flexible element — it takes exactly the remaining header width.
- Chart lines: `util` (merged GPU utilization) and `pwr` (power draw in whole watts), each a full-width sparkline with its current value.

### Vertical-bar ramp (`--bar`)

Replaces the default lower-eighths ramp (`▁▂▃▄▅▆▇█`) with the left-eighths ramp (`▏▎▍▌▋▊▉█`) — the same 1/8-block family nvtop's graphical meters use for their partial fill. The 8-level mapping (nvtop's `data_level` math) is unchanged.

### Color ramp (`--color`)

Applies a cool-to-hot color ramp (pulled from fstop's `getHeatColor` buckets: blue → brightCyan → cyan → brightMagenta → magenta → red → brightRed over 0–14 / 15–29 / 30–43 / 44–57 / 58–71 / 72–85 / 86–100) to:

- every sparkline character, where each character takes the color of its own historical value (the same quantized percentage that selects its glyph, so color and glyph always agree);
- the header temperature, which changes color as it heats up;
- the memory bar, where each filled cell takes the color of its fill position (the bar looks hotter as it fills; empty cells stay default-colored).

ANSI SGR sequences are emitted only with `--color`; each line ends with a reset.

## Testing

```
make test
```

Follows nvtop's testing methodology (`tests/nvidiaTests.c` includes the backend `.c` into the test translation unit and injects fake NVML entry points):

- `dgxtraceTests` — unit tests: ramp mapping table, refresh success/partial-failure via injected NVML entry points for all five reads, invalid-sample-stored-as-zero, per-metric plot scaling, value formatting (`97%`, `74°C`, `2340 MHz`, `38W`, `--`), error-string paths, ring-buffer wrap semantics.
- `dgxtraceE2E` — runs the real `dgxtrace` binary against a fake `libnvidia-ml.so.1` built from `tests/fake_nvml.c` (the dlopen/dlsym/nvmlInit paths execute for real): sparkline-only full-width lines with every column a valid ramp glyph and newest/oldest columns matching the fake's scripted per-metric sequences, label-mode lines with exact prelude/gap/value layout, `--all` multi-line frames, the `No GPU to monitor.` path, the init-failure message + exit 1, and the missing-library error path (skipped automatically when a real NVML library is present, e.g. on the DGX Spark).

## License

Derived from [nvtop](https://github.com/Syllo/nvtop), copyright (C) Maxime Schmitt, GPLv3. dgxtrace is therefore distributed under the same terms: GPL-3.0-or-later.
