#include "../sparkline.h"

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
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define FRAME_COLS 80
#define FRAME_BYTES (3 * FRAME_COLS)

static const unsigned char valid_glyphs[8][3] = {
    {0xE2, 0x94, 0x81},
    {0xE2, 0x94, 0x82},
    {0xE2, 0x94, 0x83},
    {0xE2, 0x94, 0x84},
    {0xE2, 0x94, 0x85},
    {0xE2, 0x94, 0x86},
    {0xE2, 0x94, 0x87},
    {0xE2, 0x96, 0x88},
};

static bool glyph_is_valid(const unsigned char *bytes) {
  for (int i = 0; i < 8; ++i)
    if (memcmp(bytes, valid_glyphs[i], 3) == 0)
      return true;
  return false;
}

static const unsigned char *expected_glyph(unsigned util) {
  return sparkline_glyph(util);
}

static pid_t spawn_svtop(const char *svtop_bin, const char *fake_lib_dir, const char *workdir,
                         const char *const *extra_env, int *out_pipe, int *err_pipe) {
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
    execl(svtop_bin, svtop_bin, "-d", "5", (char *)NULL);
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

static bool test_sparkline_frames(const char *svtop_bin, const char *fake_lib_dir) {
  int out_pipe;
  int err_pipe;
  pid_t child = spawn_svtop(svtop_bin, fake_lib_dir, NULL, (const char *const[]){NULL}, &out_pipe, &err_pipe);
  unsigned char buf[65536];
  size_t total = read_until(out_pipe, buf, sizeof(buf), now_ms() + 5000, 0, 1300);
  kill(child, SIGINT);
  int status = 0;
  waitpid(child, &status, 0);
  close(out_pipe);
  close(err_pipe);
  if (!WIFEXITED(status) || WEXITSTATUS(status) != 0) {
    fprintf(stderr, "svtop did not exit 0 on SIGINT (status %d)\n", status);
    return false;
  }
  if (total % FRAME_BYTES != 0) {
    fprintf(stderr, "output is not a whole number of frames (%zu bytes)\n", total);
    return false;
  }
  unsigned frames = total / FRAME_BYTES;
  if (frames < 2) {
    fprintf(stderr, "too few frames: %u\n", frames);
    return false;
  }
  for (unsigned f = 0; f < frames; ++f) {
    const unsigned char *row = buf + (size_t)f * FRAME_BYTES;
    for (unsigned col = 0; col < FRAME_COLS; ++col) {
      const unsigned char *glyph = row + 3 * (size_t)col;
      if (!glyph_is_valid(glyph)) {
        fprintf(stderr, "frame %u col %u: invalid glyph %02x %02x %02x\n", f, col, glyph[0], glyph[1], glyph[2]);
        return false;
      }
    }
    unsigned newest_util = (f * 37u + 11u) % 101u;
    const unsigned char *newest = row + 3 * (size_t)(FRAME_COLS - 1);
    if (memcmp(newest, expected_glyph(newest_util), 3) != 0) {
      fprintf(stderr, "frame %u: newest col mismatch (util %u)\n", f, newest_util);
      return false;
    }
    unsigned oldest_age = f > FRAME_COLS - 1 ? f - (FRAME_COLS - 1) : 0;
    unsigned oldest_util = (oldest_age * 37u + 11u) % 101u;
    if (memcmp(row, expected_glyph(oldest_util), 3) != 0) {
      fprintf(stderr, "frame %u: oldest col mismatch (util %u)\n", f, oldest_util);
      return false;
    }
  }
  return true;
}

static bool test_no_gpu(const char *svtop_bin, const char *fake_lib_dir) {
  int out_pipe;
  int err_pipe;
  pid_t child = spawn_svtop(svtop_bin, fake_lib_dir, NULL, (const char *const[]){"FAKE_NVML_COUNT=0", NULL}, &out_pipe,
                            &err_pipe);
  unsigned char buf[4096];
  size_t total = read_until(out_pipe, buf, sizeof(buf), now_ms() + 5000, 0, 5000);
  int status = 0;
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

static bool test_init_failure(const char *svtop_bin, const char *fake_lib_dir) {
  int out_pipe;
  int err_pipe;
  pid_t child = spawn_svtop(svtop_bin, fake_lib_dir, NULL, (const char *const[]){"FAKE_NVML_FAIL=1", NULL}, &out_pipe,
                            &err_pipe);
  unsigned char buf[4096];
  size_t total = read_until(err_pipe, buf, sizeof(buf), now_ms() + 5000, 0, 5000);
  int status = 0;
  waitpid(child, &status, 0);
  close(out_pipe);
  close(err_pipe);
  const char expected[] = "svtop: Fake NVML error\n";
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

static bool test_no_nvml_library(const char *svtop_bin, const char *missing_dir) {
  int out_pipe;
  int err_pipe;
  pid_t child = spawn_svtop(svtop_bin, missing_dir, "/", (const char *const[]){NULL}, &out_pipe, &err_pipe);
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
  const char prefix[] = "svtop: ";
  if (total < sizeof(prefix) - 1 || memcmp(buf, prefix, sizeof(prefix) - 1) != 0) {
    fprintf(stderr, "no-nvml run: stderr does not start with 'svtop: ' (%zu bytes)", total);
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
    fprintf(stderr, "usage: %s <svtop binary> [fake nvml dir]\n", argv[0]);
    return EXIT_FAILURE;
  }
  const char *svtop_bin = argv[1];
  char svtop_abs[PATH_MAX];
  if (!realpath(svtop_bin, svtop_abs)) {
    fprintf(stderr, "cannot resolve %s: %s\n", svtop_bin, strerror(errno));
    return EXIT_FAILURE;
  }
  svtop_bin = svtop_abs;
  const char *fake_lib_dir = argc > 2 ? argv[2] : ".";
  bool ok = true;
  if (test_sparkline_frames(svtop_bin, fake_lib_dir))
    printf("test_sparkline_frames: ok\n");
  else
    ok = false;
  if (test_no_gpu(svtop_bin, fake_lib_dir))
    printf("test_no_gpu: ok\n");
  else
    ok = false;
  if (test_init_failure(svtop_bin, fake_lib_dir))
    printf("test_init_failure: ok\n");
  else
    ok = false;
  if (real_nvml_present(fake_lib_dir))
    printf("test_no_nvml_library: skipped (real NVML present)\n");
  else if (test_no_nvml_library(svtop_bin, ".tmp-no-such-dir"))
    printf("test_no_nvml_library: ok\n");
  else
    ok = false;
  if (!ok) {
    fprintf(stderr, "svtopE2E: FAIL\n");
    return EXIT_FAILURE;
  }
  printf("svtopE2E: all ok\n");
  return EXIT_SUCCESS;
}
