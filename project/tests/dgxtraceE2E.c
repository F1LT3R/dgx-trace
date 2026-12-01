#define _GNU_SOURCE

#include "../sparkline.h"
#include "../plot.h"
#include "../dash.h"

#include <dlfcn.h>
#include <errno.h>
#include <limits.h>
#include <poll.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define FRAME_COLS 80
#define PLAIN_LINE_BYTES (3 * FRAME_COLS)
#define MAX_LINES 64

static const unsigned char valid_glyphs[8][3] = {
    {0xE2, 0x96, 0x81},
    {0xE2, 0x96, 0x82},
    {0xE2, 0x96, 0x83},
    {0xE2, 0x96, 0x84},
    {0xE2, 0x96, 0x85},
    {0xE2, 0x96, 0x86},
    {0xE2, 0x96, 0x87},
    {0xE2, 0x96, 0x88},
};

static bool glyph_is_valid(const unsigned char *bytes) {
  for (int i = 0; i < 8; ++i)
    if (memcmp(bytes, valid_glyphs[i], 3) == 0)
      return true;
  return false;
}

static const unsigned char *ramp_glyph(unsigned pct) {
  return sparkline_glyph(plot_level_index(pct));
}

static unsigned fake_utilization(unsigned tick) {
  return (tick * 37u + 11u) % 101u;
}

static unsigned fake_temperature(unsigned tick) {
  return 60u + (tick * 7u) % 20u;
}

static unsigned fake_sm_clock(unsigned tick) {
  return 1500u + (tick * 111u) % 1000u;
}

static unsigned fake_graphics_clock(unsigned tick) {
  return 2000u + (tick * 7u) % 400u;
}

static unsigned fake_power_mw(unsigned tick) {
  return 20000u + (tick * 1371u) % 30000u;
}

static unsigned fake_proc_utilization(unsigned tick) {
  return (tick * 53u + 29u) % 101u;
}

static unsigned fake_merged_utilization(unsigned tick) {
  unsigned device = fake_utilization(tick);
  unsigned process = fake_proc_utilization(tick);
  return device > process ? device : process;
}

struct line_split {
  unsigned offset[MAX_LINES];
  unsigned length[MAX_LINES];
  unsigned count;
};

static void split_lines(const unsigned char *buf, size_t total, struct line_split *split) {
  split->count = 0;
  size_t pos = 0;
  while (pos < total && split->count < MAX_LINES) {
    size_t end = pos;
    while (end < total && buf[end] != '\n')
      end++;
    split->offset[split->count] = (unsigned)pos;
    split->length[split->count] = (unsigned)(end - pos);
    split->count++;
    if (end == total)
      break;
    pos = end + 1;
  }
}

static pid_t spawn_dgxtrace(const char *dgxtrace_bin, const char *fake_lib_dir, const char *workdir,
                            const char *const *extra_env, const char *const *argv,
                            int *out_pipe, int *err_pipe) {
  int out[2];
  int err[2];
  if (pipe(out) != 0 || pipe(err) != 0) {
    perror("pipe");
    exit(EXIT_FAILURE);
  }
  pid_t child = fork();
  if (child < 0) {
    perror("fork");
    exit(EXIT_FAILURE);
  }
  if (child == 0) {
    setenv("LD_LIBRARY_PATH", fake_lib_dir, 1);
    setenv("DYLD_LIBRARY_PATH", fake_lib_dir, 1);
    for (int i = 0; extra_env[i] != NULL; ++i)
      putenv((char *)extra_env[i]);
    if (workdir && chdir(workdir) != 0)
      _exit(EXIT_FAILURE);
    dup2(out[1], STDOUT_FILENO);
    dup2(err[1], STDERR_FILENO);
    close(out[0]);
    close(out[1]);
    close(err[0]);
    close(err[1]);
    execl(dgxtrace_bin, dgxtrace_bin,
          argv[0], argv[1], argv[2], argv[3], argv[4], argv[5], argv[6], (char *)NULL);
    perror("execl");
    _exit(EXIT_FAILURE);
  }
  close(out[1]);
  close(err[1]);
  *out_pipe = out[0];
  *err_pipe = err[0];
  return child;
}

static time_t now_ms(void) {
  struct timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return ts.tv_sec * 1000L + ts.tv_nsec / 1000000L;
}

static size_t read_until(int fd, unsigned char *buf, size_t buf_size, time_t deadline_ms, time_t first_byte_ms,
                          time_t window_ms) {
  size_t total = 0;
  while (total < buf_size) {
    if (total > 0 && first_byte_ms != 0 && now_ms() - first_byte_ms > window_ms)
      break;
    if (total == 0 && now_ms() > deadline_ms)
      break;
    struct pollfd pfd = {.fd = fd, .events = POLLIN};
    int rc = poll(&pfd, 1, 100);
    if (rc < 0) {
      if (errno == EINTR)
        continue;
      perror("poll");
      break;
    }
    if (rc == 0)
      continue;
    ssize_t n = read(fd, buf + total, buf_size - total);
    if (n <= 0)
      break;
    if (total == 0)
      first_byte_ms = now_ms();
    total += (size_t)n;
  }
  return total;
}

static bool check_plain_line(const unsigned char *line, size_t len, unsigned metric, unsigned frame) {
  if (len != PLAIN_LINE_BYTES) {
    fprintf(stderr, "plain line %u frame %u: bad length %zu\n", metric, frame, len);
    return false;
  }
  for (unsigned col = 0; col < FRAME_COLS; ++col)
    if (!glyph_is_valid(line + 3 * (size_t)col)) {
      fprintf(stderr, "plain line %u frame %u col %u: invalid glyph\n", metric, frame, col);
      return false;
    }
  unsigned pct;
  switch (metric) {
  case 0:
    pct = fake_merged_utilization(frame);
    break;
  case 1:
    pct = fake_temperature(frame);
    break;
  case 2:
    pct = fake_sm_clock(frame) * 100 / 2600;
    break;
  default:
    pct = fake_power_mw(frame) / 500;
    break;
  }
  const unsigned char *newest = line + 3 * (size_t)(FRAME_COLS - 1);
  if (memcmp(newest, ramp_glyph(pct), 3) != 0) {
    fprintf(stderr, "plain line %u frame %u: newest glyph mismatch (pct %u)\n", metric, frame, pct);
    return false;
  }
  unsigned oldest_age = frame > FRAME_COLS - 1 ? frame - (FRAME_COLS - 1) : 0;
  unsigned oldest_pct;
  switch (metric) {
  case 0:
    oldest_pct = fake_merged_utilization(oldest_age);
    break;
  case 1:
    oldest_pct = fake_temperature(oldest_age);
    break;
  case 2:
    oldest_pct = fake_sm_clock(oldest_age) * 100 / 2600;
    break;
  default:
    oldest_pct = fake_power_mw(oldest_age) / 500;
    break;
  }
  if (memcmp(line, ramp_glyph(oldest_pct), 3) != 0) {
    fprintf(stderr, "plain line %u frame %u: oldest glyph mismatch (pct %u)\n", metric, frame, oldest_pct);
    return false;
  }
  return true;
}

static bool test_plain_frames(const char *dgxtrace_bin, const char *fake_lib_dir) {
  int out_pipe;
  int err_pipe;
  const char *argv[] = {"util", "-d", "5", NULL, NULL, NULL, NULL};
  pid_t child = spawn_dgxtrace(dgxtrace_bin, fake_lib_dir, NULL, (const char *const[]){NULL}, argv,
                               &out_pipe, &err_pipe);
  unsigned char buf[65536];
  size_t total = read_until(out_pipe, buf, sizeof(buf), now_ms() + 5000, 0, 1300);
  kill(child, SIGINT);
  int status = 0;
  waitpid(child, &status, 0);
  close(out_pipe);
  close(err_pipe);
  if (!WIFEXITED(status) || WEXITSTATUS(status) != 0) {
    fprintf(stderr, "plain run: dgxtrace did not exit 0 on SIGINT (status %d)\n", status);
    return false;
  }
  struct line_split split;
  split_lines(buf, total, &split);
  if (split.count < 2) {
    fprintf(stderr, "plain run: too few lines: %u\n", split.count);
    return false;
  }
  for (unsigned l = 0; l < split.count; ++l)
    if (!check_plain_line(buf + split.offset[l], split.length[l], 0, l))
      return false;
  return true;
}

static bool check_label_line(const unsigned char *line, size_t len, unsigned metric, unsigned frame) {
  const char *prelude = metric == 0 ? "util  " : "temp  ";
  unsigned spark_cols = metric == 0 ? 69 : 68;
  if (len < 6 + 3 * (size_t)spark_cols + 2) {
    fprintf(stderr, "label line %u frame %u: too short (%zu)\n", metric, frame, len);
    return false;
  }
  if (memcmp(line, prelude, 6) != 0) {
    fprintf(stderr, "label line %u frame %u: bad prelude\n", metric, frame);
    return false;
  }
  const unsigned char *glyphs = line + 6;
  for (unsigned col = 0; col < spark_cols; ++col)
    if (!glyph_is_valid(glyphs + 3 * (size_t)col)) {
      fprintf(stderr, "label line %u frame %u col %u: invalid glyph\n", metric, frame, col);
      return false;
    }
  size_t after = 6 + 3 * (size_t)spark_cols;
  if (line[after] != ' ' || line[after + 1] != ' ') {
    fprintf(stderr, "label line %u frame %u: bad gap\n", metric, frame);
    return false;
  }
  char expected[16];
  unsigned pct;
  if (metric == 0) {
    snprintf(expected, sizeof(expected), "%u%%", fake_merged_utilization(frame));
    pct = fake_merged_utilization(frame);
  } else {
    snprintf(expected, sizeof(expected), "%u°C", fake_temperature(frame));
    pct = fake_temperature(frame);
  }
  if (len != after + 2 + strlen(expected) || memcmp(line + after + 2, expected, strlen(expected)) != 0) {
    fprintf(stderr, "label line %u frame %u: bad value (want \"%s\")\n", metric, frame, expected);
    return false;
  }
  if (memcmp(glyphs + 3 * (size_t)(spark_cols - 1), ramp_glyph(pct), 3) != 0) {
    fprintf(stderr, "label line %u frame %u: newest glyph mismatch (pct %u)\n", metric, frame, pct);
    return false;
  }
  return true;
}

static bool check_sep(const unsigned char *line, size_t pos, const char *sep) {
  return memcmp(line + pos, sep, strlen(sep)) == 0;
}

static bool test_label_frames(const char *dgxtrace_bin, const char *fake_lib_dir) {
  int out_pipe;
  int err_pipe;
  const char *argv[] = {"util", "temp", "--labels", "-d", "5", NULL, NULL};
  pid_t child = spawn_dgxtrace(dgxtrace_bin, fake_lib_dir, NULL, (const char *const[]){NULL}, argv,
                               &out_pipe, &err_pipe);
  unsigned char buf[65536];
  size_t total = read_until(out_pipe, buf, sizeof(buf), now_ms() + 5000, 0, 1300);
  kill(child, SIGINT);
  int status = 0;
  waitpid(child, &status, 0);
  close(out_pipe);
  close(err_pipe);
  if (!WIFEXITED(status) || WEXITSTATUS(status) != 0) {
    fprintf(stderr, "label run: dgxtrace did not exit 0 on SIGINT (status %d)\n", status);
    return false;
  }
  struct line_split split;
  split_lines(buf, total, &split);
  if (split.count < 2) {
    fprintf(stderr, "label run: too few lines: %u\n", split.count);
    return false;
  }
  for (unsigned l = 0; l < split.count; ++l)
    if (!check_label_line(buf + split.offset[l], split.length[l], l % 2, l / 2))
      return false;
  return true;
}

static bool test_all_frames(const char *dgxtrace_bin, const char *fake_lib_dir) {
  int out_pipe;
  int err_pipe;
  const char *argv[] = {"--all", "-d", "5", NULL, NULL, NULL, NULL};
  pid_t child = spawn_dgxtrace(dgxtrace_bin, fake_lib_dir, NULL, (const char *const[]){NULL}, argv,
                               &out_pipe, &err_pipe);
  unsigned char buf[65536];
  size_t total = read_until(out_pipe, buf, sizeof(buf), now_ms() + 5000, 0, 1300);
  kill(child, SIGINT);
  int status = 0;
  waitpid(child, &status, 0);
  close(out_pipe);
  close(err_pipe);
  if (!WIFEXITED(status) || WEXITSTATUS(status) != 0) {
    fprintf(stderr, "all run: dgxtrace did not exit 0 on SIGINT (status %d)\n", status);
    return false;
  }
  struct line_split split;
  split_lines(buf, total, &split);
  if (split.count < 8) {
    fprintf(stderr, "all run: too few lines: %u\n", split.count);
    return false;
  }
  for (unsigned l = 0; l < split.count; ++l)
    if (!check_plain_line(buf + split.offset[l], split.length[l], l % 4, l / 4))
      return false;
  return true;
}

static const char *const no_gpu_env[] = {"FAKE_NVML_COUNT=0", NULL};
static const char *const init_fail_env[] = {"FAKE_NVML_FAIL=1", NULL};

static bool test_dash_frames(const char *dgxtrace_bin, const char *fake_lib_dir) {
  int out_pipe;
  int err_pipe;
  const char *argv[] = {"--dash", "-d", "5", NULL, NULL, NULL, NULL};
  pid_t child = spawn_dgxtrace(dgxtrace_bin, fake_lib_dir, NULL, (const char *const[]){NULL}, argv,
                               &out_pipe, &err_pipe);
  unsigned char buf[65536];
  size_t total = read_until(out_pipe, buf, sizeof(buf), now_ms() + 5000, 0, 1300);
  kill(child, SIGINT);
  int status = 0;
  waitpid(child, &status, 0);
  close(out_pipe);
  close(err_pipe);
  if (!WIFEXITED(status) || WEXITSTATUS(status) != 0) {
    fprintf(stderr, "dash run: dgxtrace did not exit 0 on SIGINT (status %d)\n", status);
    return false;
  }
  struct line_split split;
  split_lines(buf, total, &split);
  if (split.count < 6) {
    fprintf(stderr, "dash run: too few lines: %u\n", split.count);
    return false;
  }

  char hostname[256];
  if (gethostname(hostname, sizeof(hostname)) != 0)
    snprintf(hostname, sizeof(hostname), "unknown");

  for (unsigned l = 0; l < split.count; ++l) {
    unsigned frame = l / 3;
    unsigned row = l % 3;
    const unsigned char *line = buf + split.offset[l];
    size_t len = split.length[l];
    if (row == 0) {
      char temp[8], clock[16], mem[16];
      snprintf(temp, sizeof(temp), "%u\xC2\xB0" "C", fake_temperature(frame));
      unsigned clock_value = fake_graphics_clock(frame) > fake_sm_clock(frame) ? fake_graphics_clock(frame) : fake_sm_clock(frame);
      snprintf(clock, sizeof(clock), "%u MHz", clock_value);
      snprintf(mem, sizeof(mem), "%llu Gb", (unsigned long long)dash_gib_round(53687091200ULL));
      size_t fixed = strlen(hostname) + 3 + strlen(temp) + 3 + strlen(clock) + 3 + 1 + strlen(mem);
      if (len < fixed + 3 || (len - fixed) % 3 != 0) {
        fprintf(stderr, "dash header frame %u: bad length %zu (fixed %zu)\n", frame, len, fixed);
        return false;
      }
      unsigned bar_width = (unsigned)((len - fixed) / 3);
      size_t pos = 0;
      if (memcmp(line + pos, hostname, strlen(hostname)) != 0) {
        fprintf(stderr, "dash header frame %u: bad hostname\n", frame);
        return false;
      }
      pos += strlen(hostname);
      if (!check_sep(line, pos, " | ")) {
        fprintf(stderr, "dash header frame %u: bad sep 1\n", frame);
        return false;
      }
      pos += 3;
      if (memcmp(line + pos, temp, strlen(temp)) != 0 || !check_sep(line, pos + strlen(temp), " | ")) {
        fprintf(stderr, "dash header frame %u: bad temp\n", frame);
        return false;
      }
      pos += strlen(temp) + 3;
      if (memcmp(line + pos, clock, strlen(clock)) != 0 ||
          !check_sep(line, pos + strlen(clock), " | ")) {
        fprintf(stderr, "dash header frame %u: bad clock\n", frame);
        return false;
      }
      pos += strlen(clock) + 3;
      unsigned filled_seen = 0;
      for (unsigned i = 0; i < bar_width; ++i) {
        const unsigned char *cell = line + pos + 3 * (size_t)i;
        if (memcmp(cell, dash_bar_filled, 3) == 0)
          filled_seen++;
        else if (memcmp(cell, dash_bar_empty, 3) != 0) {
          fprintf(stderr, "dash header frame %u: bad bar cell %u\n", frame, i);
          return false;
        }
      }
      unsigned filled_expected = dash_mem_bar_fill(107374182400ULL, 53687091200ULL, bar_width);
      if (filled_seen != filled_expected) {
        fprintf(stderr, "dash header frame %u: bar fill %u, want %u\n", frame, filled_seen,
                filled_expected);
        return false;
      }
      pos += 3 * (size_t)bar_width;
      if (line[pos] != ' ' || memcmp(line + pos + 1, mem, strlen(mem)) != 0 ||
          pos + 1 + strlen(mem) != len) {
        fprintf(stderr, "dash header frame %u: bad mem tail\n", frame);
        return false;
      }
    } else {
      const char *prelude = row == 1 ? "util " : "pwr  ";
      if (len < 5 + 3 + 1 + 3) {
        fprintf(stderr, "dash line %u frame %u: too short\n", row, frame);
        return false;
      }
      if (memcmp(line, prelude, 5) != 0) {
        fprintf(stderr, "dash line %u frame %u: bad prelude\n", row, frame);
        return false;
      }
      unsigned value_len;
      unsigned pct;
      char expected[16];
      if (row == 1) {
        pct = fake_merged_utilization(frame);
        snprintf(expected, sizeof(expected), "%u%%", pct);
        value_len = (unsigned)strlen(expected);
      } else {
        unsigned mw = fake_power_mw(frame);
        snprintf(expected, sizeof(expected), "%uW", mw / 1000);
        pct = mw / 500;
        value_len = (unsigned)strlen(expected);
      }
      size_t tail = 1 + value_len;
      if (len < 5 + 3 + tail || (len - 5 - tail) % 3 != 0) {
        fprintf(stderr, "dash line %u frame %u: bad length %zu\n", row, frame, len);
        return false;
      }
      if (line[len - tail] != ' ' || memcmp(line + len - tail + 1, expected, value_len) != 0) {
        fprintf(stderr, "dash line %u frame %u: bad value (want \"%s\")\n", row, frame, expected);
        return false;
      }
      unsigned spark_cols = (unsigned)((len - 5 - tail) / 3);
      for (unsigned col = 0; col < spark_cols; ++col) {
        const unsigned char *glyph = line + 5 + 3 * (size_t)col;
        if (!glyph_is_valid(glyph)) {
          fprintf(stderr, "dash line %u frame %u col %u: invalid glyph\n", row, frame, col);
          return false;
        }
      }
      const unsigned char *newest = line + 5 + 3 * (size_t)(spark_cols - 1);
      if (memcmp(newest, ramp_glyph(pct), 3) != 0) {
        fprintf(stderr, "dash line %u frame %u: newest glyph mismatch (pct %u)\n", row, frame, pct);
        return false;
      }
    }
  }
  return true;
}

static bool test_dash_shared_memory(const char *dgxtrace_bin, const char *fake_lib_dir) {
  int out_pipe;
  int err_pipe;
  const char *const extra_env[] = {"FAKE_NVML_MEM_UNSUPPORTED=1", NULL};
  const char *argv[] = {"--dash", "-d", "5", NULL, NULL, NULL, NULL};
  pid_t child = spawn_dgxtrace(dgxtrace_bin, fake_lib_dir, NULL, extra_env, argv, &out_pipe,
                               &err_pipe);
  unsigned char buf[65536];
  size_t total = read_until(out_pipe, buf, sizeof(buf), now_ms() + 5000, 0, 1300);
  kill(child, SIGINT);
  int status = 0;
  waitpid(child, &status, 0);
  close(out_pipe);
  close(err_pipe);
  if (!WIFEXITED(status) || WEXITSTATUS(status) != 0) {
    fprintf(stderr, "shared-memory dash run: dgxtrace did not exit 0 on SIGINT (status %d)\n",
            status);
    return false;
  }
  struct line_split split;
  split_lines(buf, total, &split);
  if (split.count < 6) {
    fprintf(stderr, "shared-memory dash run: too few lines: %u\n", split.count);
    return false;
  }
  char hostname[256];
  if (gethostname(hostname, sizeof(hostname)) != 0)
    snprintf(hostname, sizeof(hostname), "unknown");
  struct stat meminfo_stat;
  bool have_proc_meminfo = stat("/proc/meminfo", &meminfo_stat) == 0;
  for (unsigned l = 0; l < split.count; l += 3) {
    const unsigned char *line = buf + split.offset[l];
    size_t len = split.length[l];
    size_t pos = 0;
    if (memcmp(line + pos, hostname, strlen(hostname)) != 0) {
      fprintf(stderr, "shared-memory dash: bad hostname\n");
      return false;
    }
    pos += strlen(hostname);
    const unsigned char *q = line + pos;
    for (int sep = 0; sep < 3; ++sep) {
      q = memmem(q, len - (size_t)(q - line), " | ", 3);
      if (!q) {
        fprintf(stderr, "shared-memory dash: missing sep %d\n", sep + 1);
        return false;
      }
      q += 3;
    }
    pos = (size_t)(q - line);
    if (len < pos + 6) {
      fprintf(stderr, "shared-memory dash: header too short\n");
      return false;
    }
    if (have_proc_meminfo) {
      if (len < pos + 3 + 5 || memcmp(line + len - 3, " Gb", 3) != 0) {
        fprintf(stderr, "shared-memory dash: header should end with ' Gb'\n");
        return false;
      }
      size_t bar_end = len - 4;
      if ((bar_end - pos) % 3 != 0) {
        fprintf(stderr, "shared-memory dash: bad bar length\n");
        return false;
      }
      for (size_t b = pos; b < bar_end; b += 3) {
        if (memcmp(line + b, dash_bar_filled, 3) != 0 && memcmp(line + b, dash_bar_empty, 3) != 0) {
          fprintf(stderr, "shared-memory dash: bad bar cell\n");
          return false;
        }
      }
    } else {
      if (len < pos + 6 || (len - pos - 3) % 3 != 0) {
        fprintf(stderr, "shared-memory dash: header should end with ' --'\n");
        return false;
      }
      if (memcmp(line + len - 3, " --", 3) != 0) {
        fprintf(stderr, "shared-memory dash: expected ' --' tail\n");
        return false;
      }
      for (size_t b = pos; b < len - 3; b += 3) {
        if (memcmp(line + b, dash_bar_empty, 3) != 0) {
          fprintf(stderr, "shared-memory dash: bar should be entirely empty\n");
          return false;
        }
      }
    }
  }
  return true;
}

static bool test_no_gpu(const char *dgxtrace_bin, const char *fake_lib_dir) {
  int out_pipe;
  int err_pipe;
  const char *argv[] = {"-d", "5", NULL, NULL, NULL, NULL, NULL};
  pid_t child = spawn_dgxtrace(dgxtrace_bin, fake_lib_dir, NULL, no_gpu_env, argv, &out_pipe, &err_pipe);
  unsigned char buf[4096];
  size_t total = read_until(out_pipe, buf, sizeof(buf), now_ms() + 5000, 0, 5000);
  int status = 0;
  kill(child, SIGINT);
  waitpid(child, &status, 0);
  close(out_pipe);
  close(err_pipe);
  const char expected[] = "No GPU to monitor.\n";
  if (!WIFEXITED(status) || WEXITSTATUS(status) != 0) {
    fprintf(stderr, "no-gpu run: exit status %d\n", status);
    return false;
  }
  if (total != sizeof(expected) - 1 || memcmp(buf, expected, sizeof(expected) - 1) != 0) {
    fprintf(stderr, "no-gpu run: unexpected output (%zu bytes)\n", total);
    return false;
  }
  return true;
}

static bool test_init_failure(const char *dgxtrace_bin, const char *fake_lib_dir) {
  int out_pipe;
  int err_pipe;
  const char *argv[] = {"-d", "5", NULL, NULL, NULL, NULL, NULL};
  pid_t child = spawn_dgxtrace(dgxtrace_bin, fake_lib_dir, NULL, init_fail_env, argv, &out_pipe, &err_pipe);
  unsigned char buf[4096];
  size_t total = read_until(err_pipe, buf, sizeof(buf), now_ms() + 5000, 0, 5000);
  int status = 0;
  waitpid(child, &status, 0);
  close(out_pipe);
  close(err_pipe);
  const char expected[] = "dgxtrace: Fake NVML error\n";
  if (!WIFEXITED(status) || WEXITSTATUS(status) != 1) {
    fprintf(stderr, "init-failure run: exit status %d (want 1)\n", status);
    return false;
  }
  if (total != sizeof(expected) - 1 || memcmp(buf, expected, sizeof(expected) - 1) != 0) {
    fprintf(stderr, "init-failure run: unexpected stderr (%zu bytes)\n", total);
    return false;
  }
  return true;
}

static bool test_no_nvml_library(const char *dgxtrace_bin, const char *missing_dir) {
  int out_pipe;
  int err_pipe;
  const char *argv[] = {"-d", "5", NULL, NULL, NULL, NULL, NULL};
  pid_t child = spawn_dgxtrace(dgxtrace_bin, missing_dir, "/", (const char *const[]){NULL}, argv, &out_pipe,
                               &err_pipe);
  unsigned char buf[8192];
  size_t total = read_until(err_pipe, buf, sizeof(buf), now_ms() + 5000, 0, 5000);
  int status = 0;
  kill(child, SIGINT);
  waitpid(child, &status, 0);
  close(out_pipe);
  close(err_pipe);
  if (!WIFEXITED(status) || WEXITSTATUS(status) != 1) {
    fprintf(stderr, "no-nvml run: exit status %d (want 1)\n", status);
    return false;
  }
  const char prefix[] = "dgxtrace: ";
  if (total < sizeof(prefix) - 1 || memcmp(buf, prefix, sizeof(prefix) - 1) != 0) {
    fprintf(stderr, "no-nvml run: stderr does not start with 'dgxtrace: ' (%zu bytes)", total);
    for (size_t i = 0; i < total && i < 64; ++i)
      fprintf(stderr, " %02x", buf[i]);
    fprintf(stderr, "\n");
    return false;
  }
  return true;
}

static bool real_nvml_present(const char *fake_lib_dir) {
  unsetenv("LD_LIBRARY_PATH");
  unsetenv("DYLD_LIBRARY_PATH");
  void *handle = dlopen("libnvidia-ml.so.1", RTLD_LAZY);
  if (!handle)
    handle = dlopen("libnvidia-ml.so", RTLD_LAZY);
  if (!handle)
    return false;
  bool real = true;
  Dl_info info;
  void *symbol = dlsym(handle, "nvmlInit");
  if (!symbol)
    symbol = dlsym(handle, "nvmlInit_v2");
  if (symbol && dladdr(symbol, &info) && info.dli_fname) {
    if (info.dli_fname[0] != '/')
      real = false;
    else if (fake_lib_dir && fake_lib_dir[0] != '\0' &&
             strncmp(info.dli_fname, fake_lib_dir, strlen(fake_lib_dir)) == 0)
      real = false;
    else if (fake_lib_dir && strcmp(fake_lib_dir, ".") == 0) {
      char cwd[PATH_MAX];
      if (getcwd(cwd, sizeof(cwd)) && strncmp(info.dli_fname, cwd, strlen(cwd)) == 0)
        real = false;
    }
  }
  dlclose(handle);
  return real;
}

int main(int argc, char **argv) {
  if (argc < 2) {
    fprintf(stderr, "usage: %s <dgxtrace binary> [fake nvml dir]\n", argv[0]);
    return EXIT_FAILURE;
  }
  const char *dgxtrace_bin = argv[1];
  char dgxtrace_abs[PATH_MAX];
  if (!realpath(dgxtrace_bin, dgxtrace_abs)) {
    fprintf(stderr, "cannot resolve %s: %s\n", dgxtrace_bin, strerror(errno));
    return EXIT_FAILURE;
  }
  dgxtrace_bin = dgxtrace_abs;
  const char *fake_lib_dir = argc > 2 ? argv[2] : ".";
  bool ok = true;
  if (test_plain_frames(dgxtrace_bin, fake_lib_dir))
    printf("test_plain_frames: ok\n");
  else
    ok = false;
  if (test_label_frames(dgxtrace_bin, fake_lib_dir))
    printf("test_label_frames: ok\n");
  else
    ok = false;
  if (test_all_frames(dgxtrace_bin, fake_lib_dir))
    printf("test_all_frames: ok\n");
  else
    ok = false;
  if (test_dash_frames(dgxtrace_bin, fake_lib_dir))
    printf("test_dash_frames: ok\n");
  else
    ok = false;
  if (test_dash_shared_memory(dgxtrace_bin, fake_lib_dir))
    printf("test_dash_shared_memory: ok\n");
  else
    ok = false;
  if (test_no_gpu(dgxtrace_bin, fake_lib_dir))
    printf("test_no_gpu: ok\n");
  else
    ok = false;
  if (test_init_failure(dgxtrace_bin, fake_lib_dir))
    printf("test_init_failure: ok\n");
  else
    ok = false;
  if (real_nvml_present(fake_lib_dir))
    printf("test_no_nvml_library: skipped (real NVML present)\n");
  else if (test_no_nvml_library(dgxtrace_bin, ".tmp-no-such-dir"))
    printf("test_no_nvml_library: ok\n");
  else
    ok = false;
  if (!ok) {
    fprintf(stderr, "dgxtraceE2E: FAIL\n");
    return EXIT_FAILURE;
  }
  printf("dgxtraceE2E: all ok\n");
  return EXIT_SUCCESS;
}
