#include "interface_ring_buffer.h"
#include "metrics.h"
#include "nvidia_nvml.h"
#include "sparkline.h"

#include <getopt.h>
#include <locale.h>
#include <signal.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <wctype.h>

#include <sys/ioctl.h>
#include <termios.h>

static volatile sig_atomic_t signal_exit = 0;
static volatile sig_atomic_t signal_resize_win = 0;
static volatile sig_atomic_t signal_cont_received = 0;

static void exit_handler(int signum) {
  (void)signum;
  signal_exit = 1;
}

static void resize_handler(int signum) {
  (void)signum;
  signal_resize_win = 1;
}

static void cont_handler(int signum) {
  (void)signum;
  signal_cont_received = 1;
}

static const char helpstring[] = "Available options:\n"
                                 "  util|temp|clock|power   : Metrics to trace (default: all)\n"
                                 "  -a --all                : Trace all metrics\n"
                                 "  -L --labels             : Show label and value text\n"
                                 "  -d --delay              : Select the refresh rate (1 == 0.1s)\n"
                                 "  -v --version            : Print the version and exit\n"
                                 "  -h --help               : Print help and exit\n";

static const char versionString[] = "dgxtrace version 0.1.0";

static const struct option long_opts[] = {
    {.name = "all", .has_arg = no_argument, .flag = NULL, .val = 'a'},
    {.name = "labels", .has_arg = no_argument, .flag = NULL, .val = 'L'},
    {.name = "label", .has_arg = no_argument, .flag = NULL, .val = 'L'},
    {.name = "delay", .has_arg = required_argument, .flag = NULL, .val = 'd'},
    {.name = "version", .has_arg = no_argument, .flag = NULL, .val = 'v'},
    {.name = "help", .has_arg = no_argument, .flag = NULL, .val = 'h'},
    {0, 0, 0, 0},
};

static const char opts[] = "aLhd:v";

static unsigned terminal_width(void) {
  struct winsize ws;
  if (ioctl(STDOUT_FILENO, TIOCGWINSZ, &ws) == 0 && ws.ws_col > 0)
    return ws.ws_col;
  return 80;
}

static void restore_terminal(bool is_tty, bool termios_saved, const struct termios *saved_termios) {
  if (is_tty && termios_saved)
    tcsetattr(STDOUT_FILENO, TCSANOW, saved_termios);
  if (is_tty)
    fputs("\x1b[?7h\x1b[?25h\n", stdout);
}

static void fail_exit(const char *message, int status) {
  fprintf(stderr, "dgxtrace: %s\n", message);
  exit(status);
}

int main(int argc, char **argv) {
  (void)setlocale(LC_CTYPE, "");

  opterr = 0;
  bool update_interval_option_set = false;
  int update_interval_option;
  bool all_option = false;
  bool labels_option = false;
  while (true) {
    int optchar = getopt_long(argc, argv, opts, long_opts, NULL);
    if (optchar == -1)
      break;
    switch (optchar) {
    case 'a':
      all_option = true;
      break;
    case 'L':
      labels_option = true;
      break;
    case 'd': {
      char *endptr = NULL;
      long int delay_val = strtol(optarg, &endptr, 0);
      if (endptr == optarg) {
        fprintf(stderr, "Error: The delay must be a positive value "
                        "representing tenths of seconds\n");
        exit(EXIT_FAILURE);
      }
      if (delay_val < 0) {
        fprintf(stderr, "Error: A negative delay requires a time machine!\n");
        exit(EXIT_FAILURE);
      }
      update_interval_option_set = true;
      update_interval_option = (int)delay_val * 100u;
      if (update_interval_option > 99900)
        update_interval_option = 99900;
      if (update_interval_option < 100)
        update_interval_option = 100;
    } break;
    case 'v':
      printf("%s\n", versionString);
      exit(EXIT_SUCCESS);
    case 'h':
      printf("%s\n%s", versionString, helpstring);
      exit(EXIT_SUCCESS);
    case ':':
    case '?':
      switch (optopt) {
      case 'd':
        fprintf(stderr, "Error: The delay option takes a positive value "
                        "representing tenths of seconds\n");
        break;
      default:
        fprintf(stderr, "Unhandled error in getopt missing argument\n");
        exit(EXIT_FAILURE);
      }
      exit(EXIT_FAILURE);
    }
  }
  if (!update_interval_option_set)
    update_interval_option = 1000;

  if (MB_CUR_MAX == 1 || !iswprint((wint_t)0x2588)) {
    fprintf(stderr, "dgxtrace needs a UTF-8 locale to draw the sparkline\n");
    return EXIT_FAILURE;
  }

  unsigned selected[metric_count];
  unsigned num_selected = 0;
  if (all_option) {
    for (unsigned m = 0; m < metric_count; ++m)
      selected[num_selected++] = m;
  } else {
    for (int i = optind; i < argc; ++i) {
      const struct dgxtrace_metric_def *def = dgxtrace_metric_by_name(argv[i]);
      if (!def)
        fail_exit("unknown metric (expected util, temp, clock or power)", EXIT_FAILURE);
      unsigned metric = (unsigned)(def - dgxtrace_metrics);
      bool already = false;
      for (unsigned m = 0; m < num_selected; ++m) {
        if (selected[m] == metric)
          already = true;
      }
      if (!already)
        selected[num_selected++] = metric;
    }
    if (num_selected == 0) {
      for (unsigned m = 0; m < metric_count; ++m)
        selected[num_selected++] = m;
    }
  }

  struct sigaction siga;
  siga.sa_flags = 0;
  sigemptyset(&siga.sa_mask);
  siga.sa_handler = exit_handler;

  if (sigaction(SIGINT, &siga, NULL) != 0) {
    perror("Impossible to set signal handler for SIGINT: ");
    exit(EXIT_FAILURE);
  }
  if (sigaction(SIGQUIT, &siga, NULL) != 0) {
    perror("Impossible to set signal handler for SIGQUIT: ");
    exit(EXIT_FAILURE);
  }
  siga.sa_handler = resize_handler;
  if (sigaction(SIGWINCH, &siga, NULL) != 0) {
    perror("Impossible to set signal handler for SIGWINCH: ");
    exit(EXIT_FAILURE);
  }
  siga.sa_handler = cont_handler;
  if (sigaction(SIGCONT, &siga, NULL) != 0) {
    perror("Impossible to set signal handler for SIGCONT: ");
    exit(EXIT_FAILURE);
  }

  unsigned allDevCount = 0;
  if (!nvidia_nvml_init(&allDevCount)) {
    fprintf(stderr, "dgxtrace: %s\n", nvidia_nvml_last_error_string());
    return EXIT_FAILURE;
  }
  if (allDevCount == 0) {
    fprintf(stdout, "No GPU to monitor.\n");
    return EXIT_SUCCESS;
  }

  unsigned prelude_width = 0;
  for (unsigned i = 0; i < num_selected; ++i) {
    unsigned len = (unsigned)strlen(dgxtrace_metrics[selected[i]].label);
    if (len > prelude_width)
      prelude_width = len;
  }
  prelude_width += 2;

  unsigned width = terminal_width();
  interface_ring_buffer ring;
  interface_alloc_ring_buffer(1, metric_count, width, &ring);

  bool is_tty = isatty(STDOUT_FILENO) != 0;
  struct termios saved_termios;
  bool termios_saved = false;
  if (is_tty && tcgetattr(STDOUT_FILENO, &saved_termios) == 0) {
    struct termios uncooked = saved_termios;
    uncooked.c_lflag &= ~(ICANON | ECHO);
    if (tcsetattr(STDOUT_FILENO, TCSANOW, &uncooked) == 0)
      termios_saved = true;
  }
  if (is_tty)
    fputs("\x1b[?25l\x1b[?7l", stdout);

  char *rows = malloc(3 * (size_t)width * (size_t)num_selected);
  if (!rows) {
    perror("Cannot allocate memory: ");
    restore_terminal(is_tty, termios_saved, &saved_termios);
    interface_free_ring_buffer(&ring);
    nvidia_nvml_shutdown();
    return EXIT_FAILURE;
  }

  struct gpuinfo_dynamic_info dynamic_info;
  char value[32];

  while (!signal_exit) {
    if (signal_resize_win || signal_cont_received) {
      signal_resize_win = 0;
      signal_cont_received = 0;
      unsigned new_width = terminal_width();
      if (new_width != width) {
        width = new_width;
        char *resized = realloc(rows, 3 * (size_t)width * (size_t)num_selected);
        if (!resized) {
          signal_exit = 1;
          break;
        }
        rows = resized;
      }
    }

    nvidia_nvml_refresh_dynamic_info(&dynamic_info);

    for (unsigned m = 0; m < metric_count; ++m)
      interface_ring_buffer_push(&ring, 0, m, dgxtrace_metric_percentage(&dynamic_info, m));

    for (unsigned i = 0; i < num_selected; ++i) {
      unsigned metric = selected[i];
      char *line = rows + 3 * (size_t)width * (size_t)i;
      size_t line_bytes = 0;

      if (labels_option) {
        const struct dgxtrace_metric_def *def = dgxtrace_metrics + metric;
        dgxtrace_metric_value(&dynamic_info, metric, value, sizeof(value));
        unsigned value_cols = dgxtrace_utf8_column_count(value);
        unsigned line_cols = width;
        if (line_cols < prelude_width + 2 + value_cols)
          line_cols = prelude_width + 2 + value_cols;
        unsigned spark_cols = line_cols - prelude_width - 2 - value_cols;
        const char *label = def->label;
        unsigned label_len = (unsigned)strlen(label);
        memcpy(line + line_bytes, label, label_len);
        line_bytes += label_len;
        for (unsigned c = 0; c < prelude_width - label_len; ++c) {
          line[line_bytes++] = ' ';
        }
        unsigned stored = interface_ring_buffer_data_stored(&ring, 0, metric);
        for (unsigned col = 0; col < spark_cols; ++col) {
          unsigned age = spark_cols - 1 - col;
          unsigned sample = stored > age ? interface_ring_buffer_get(&ring, 0, metric, stored - 1 - age)
                                         : interface_ring_buffer_get(&ring, 0, metric, 0);
          memcpy(line + line_bytes, sparkline_glyph(sample), 3);
          line_bytes += 3;
        }
        line[line_bytes++] = ' ';
        line[line_bytes++] = ' ';
        unsigned value_len = (unsigned)strlen(value);
        memcpy(line + line_bytes, value, value_len);
        line_bytes += value_len;
      } else {
        unsigned stored = interface_ring_buffer_data_stored(&ring, 0, metric);
        for (unsigned col = 0; col < width; ++col) {
          unsigned age = width - 1 - col;
          unsigned sample = stored > age ? interface_ring_buffer_get(&ring, 0, metric, stored - 1 - age)
                                         : interface_ring_buffer_get(&ring, 0, metric, 0);
          memcpy(line + 3 * (size_t)col, sparkline_glyph(sample), 3);
        }
        line_bytes = 3 * (size_t)width;
      }

      if (is_tty) {
        char home[16];
        int n = snprintf(home, sizeof(home), "\x1b[%u;1H", (unsigned)(i + 1));
        fwrite(home, 1, (size_t)n, stdout);
      }
      fwrite(line, 1, line_bytes, stdout);
      if (!is_tty)
        fputc('\n', stdout);
      fflush(stdout);
    }

#if _POSIX_C_SOURCE >= 199309L
    struct timespec tv = {.tv_sec = update_interval_option / 1000,
                          .tv_nsec = (update_interval_option % 1000) * 1000000};
    nanosleep(&tv, &tv);
#else
    int sec = update_interval_option / 1000;
    sleep(sec > 0 ? sec : 1);
#endif
  }

  restore_terminal(is_tty, termios_saved, &saved_termios);
  free(rows);
  interface_free_ring_buffer(&ring);
  nvidia_nvml_shutdown();

  return EXIT_SUCCESS;
}
