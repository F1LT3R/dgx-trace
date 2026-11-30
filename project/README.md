# svtop

svtop (Spark version of nvtop) is a single-purpose GPU monitor for the NVIDIA DGX Spark. It outputs exactly one thing: the GPU 0 utilization history as a full-terminal-width character sparkline, and nothing else.

```
▁▁▂▃▃▄▄▅▆▆▇█▇▆▄▃▂▂▁▁▁▂▃▄▅▆▇▇▇█▇▆▅▄▃▂▂▁▁▁▁▁▂▃▃▄▅▅▆▇▇███▇▇▆▅▄▃▂▂▁...
```

## Sparkline

- One character column = one poll sample. The line spans the **full character width** of the terminal; the newest sample is at the right edge and the graph scrolls left, one column per poll.
- The 8-character ramp is the eighths-block family (the same 1/8-block precision nvtop's graphical meters use internally):

  | ramp position | glyph | utilization |
  |---|---|---|
  | 1 | `▁` | 0–12 % |
  | 2 | `▂` | 13–24 % |
  | 3 | `▃` | 25–37 % |
  | 4 | `▄` | 38–49 % |
  | 5 | `▅` | 50–62 % |
  | 6 | `▆` | 63–74 % |
  | 7 | `▇` | 75–87 % |
  | 8 | `█` | 88–100 % |

- When the history is shorter than the terminal (start-up), the oldest available sample repeats across the remaining left columns, exactly like nvtop's plot renderer repeats its oldest sample beyond the stored history.
- A failed utilization read stores a `0` sample (nvtop's `save_current_data_to_ring` semantics for an invalid `gpu_util_rate` field), so a transient NVML hiccup shows as a dip, not a freeze.
- Terminal width is re-read on `SIGWINCH`/`SIGCONT` (nvtop's resize handling); the row is redrawn in place (cursor hidden, autowrap off, `ICANON`/`ECHO` disabled while running, all restored on exit).
- Requires a UTF-8 locale (exits with an error message otherwise).

## nvtop methodology

svtop is derived from [nvtop](https://github.com/Syllo/nvtop) (commit `a174eb9`) and keeps its sampling, polling, and device-reading methodology; only the output is different (one sparkline row instead of the full TUI).

| nvtop source | svtop file | what it provides |
|---|---|---|
| `src/extract_gpuinfo_nvidia.c` | `nvidia_nvml.c` | NVML loading: `dlopen("libnvidia-ml.so.1")` → fallback `libnvidia-ml.so`, `dlsym` of entry points with the v2-suffix fallbacks, `nvmlInit`, device enumeration via `nvmlDeviceGetCount`/`nvmlDeviceGetHandleByIndex`, per-refresh `RESET_ALL` valid-bit reset then `nvmlDeviceGetUtilizationRates` → `gpu_util_rate` with the `SET_GPUINFO_DYNAMIC` valid bit, error reporting via `last_nvml_return_status` + `nvmlErrorString` |
| `include/nvtop/extract_gpuinfo_common.h` | `nvidia_nvml.h` | the `IS_VALID`/`SET_VALID`/`SET_VALUE` valid-bit macros and the `gpuinfo_dynamic_info` field-validity pattern, reduced to the single `gpu_util_rate` field svtop plots |
| `include/nvtop/interface_ring_buffer.h` + `src/interface_ring_buffer.c` | `interface_ring_buffer.h` / `interface_ring_buffer.c` | the sample-history ring buffer, pulled verbatim (`push`/`get`/`data_stored`/`empty`), one device × one metric |
| `src/nvtop.c` | `svtop.c` | the main loop and CLI: `setlocale(LC_CTYPE, "")` first, the `-d` delay option (tenths of a second, clamped to 100–99900 ms exactly like nvtop, default 1000 ms — nvtop's interactive default), `SIGINT`/`SIGQUIT` → quit, `SIGWINCH`/`SIGCONT` → re-measure the terminal, the sample → push-to-ring → draw tick order, the `nanosleep` per-tick sleep (nvtop's snapshot-loop sleep block), and the `"No GPU to monitor.\n"` no-device message |

Two deliberate deviations from the pulled code, both fixes for latent bugs that nvtop never triggers because it never prints the affected strings:

1. `nvidia_nvml.c` copies NVML/dlopen error messages into its own buffer. nvtop keeps raw pointers into the dylib's `nvmlErrorString` result / `dlerror` buffer, which dangle after the `dlclose`/next `dlopen` in the init-error path.
2. `nvidia_nvml.c` stops trying the second library name when the first library loaded but `nvmlInit` refused (the driver is present and broken; the unversioned name resolves to the same driver). nvtop would try both and the second `dlopen` failure would overwrite the informative error string.

Everything else — including the ring buffer's exact wrap semantics (it holds at most `buffer_size - 1` samples) — is nvtop's behavior as-is.

## Building

```
make
```

Produces `./svtop` (plain C, no dependencies beyond libc/dl). Build and test on Linux (DGX Spark) or macOS (development); the NVML side is driver-only, so macOS is a development platform, not a target.

## Running

```
./svtop              # 1000 ms polling, like nvtop's default
./svtop -d 5         # 0.5 s polling (tenths of a second, nvtop semantics)
./svtop -d 1000      # capped at 99.9 s
./svtop -v           # version
./svtop -h           # help
```

Ctrl+C (or SIGQUIT) quits. With no NVIDIA driver or no GPU, svtop prints an error (or `No GPU to monitor.`) and exits, mirroring nvtop.

## Testing

```
make test
```

Follows nvtop's testing methodology (`tests/nvidiaTests.c` includes the backend `.c` into the test translation unit and injects fake NVML entry points):

- `svtopTests` — unit tests: ramp mapping table, refresh success/invalidation via injected `nvmlDeviceGetUtilizationRates`, invalid-sample-stored-as-zero, error-string paths, ring-buffer wrap semantics.
- `svtopE2E` — runs the real `svtop` binary against a fake `libnvidia-ml.so.1` built from `tests/fake_nvml.c` (the dlopen/dlsym/nvmlInit paths execute for real): full-width frames with every column a valid ramp glyph and newest/oldest columns matching the fake's scripted utilization sequence, the `No GPU to monitor.` path, the init-failure message + exit 1, and the missing-library error path (skipped automatically when a real NVML library is present, e.g. on the DGX Spark).

## License

Derived from [nvtop](https://github.com/Syllo/nvtop), copyright (C) Maxime Schmitt, GPLv3. svtop is therefore distributed under the same terms: GPL-3.0-or-later.
