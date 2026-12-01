#include "dash.h"
#include "heat.h"
#include "interface_ring_buffer.h"
#include "metrics.h"
#include "nvidia_nvml.h"
#include "plot.h"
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
                                 "  -D --dash               : Dashboard view (header + util + pwr)\n"
                                 "  -b --bar                : Sparklines with the vertical-bar glyph ramp\n"
                                 "  -C --color              : Cool-to-hot color ramp on sparklines, temp and memory bar\n"
                                 "  -d --delay              : Select the refresh rate (1 == 0.1s)\n"
                                 "  -v --version            : Print the version and exit\n"
                                 "  -h --help               : Print help and exit\n";

static const char versionString[] = "dgxtrace version 0.1.0";

static const struct option long_opts[] = {
    {.name = "all", .has_arg = no_argument, .flag = NULL, .val = 'a'},
    {.name = "labels", .has_arg = no_argument, .flag = NULL, .val = 'L'},
    {.name = "label", .has_arg = no_argument, .flag = NULL, .val = 'L'},
    {.name = "dash", .has_arg = no_argument, .flag = NULL, .val = 'D'},
    {.name = "bar", .has_arg = no_argument, .flag = NULL, .val = 'b'},
    {.name = "color", .has_arg = no_argument, .flag = NULL, .val = 'C'},
    {.name = "delay", .has_arg = required_argument, .flag = NULL, .val = 'd'},
    {.name = "version", .has_arg = no_argument, .flag = NULL, .val = 'v'},
    {.name = "help", .has_arg = no_argument, .flag = NULL, .val = 'h'},
    {0, 0, 0, 0},
};

static const char opts[] = "aLDbChd:v";

static const size_t line_stride_factor = 24;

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

static void append_text(char *line, size_t *pos, const char *text) {
  size_t len = strlen(text);
  memcpy(line + *pos, text, len);
  *pos += len;
}

static void append_colored_text(char *line, size_t *pos, const char *text, bool color, int *cur_color,
                                unsigned heat_pct) {
  int index = (int)heat_color_index(heat_pct);
  if (color && *cur_color != index) {
    append_text(line, pos, heat_color_codes[index]);
    *cur_color = index;
  }
  append_text(line, pos, text);
}

static void append_glyph(char *line, size_t *pos, const unsigned char *glyph, bool color, int *cur_color,
                         unsigned heat_pct) {
  int index = (int)heat_color_index(heat_pct);
  if (color && *cur_color != index) {
    append_text(line, pos, heat_color_codes[index]);
    *cur_color = index;
  }
  memcpy(line + *pos, glyph, 3);
  *pos += 3;
}

static void finish_line(char *line, size_t *pos, bool color, int *cur_color) {
  if (color && *cur_color != -1) {
    append_text(line, pos, heat_color_reset);
    *cur_color = -1;
  }
}

static size_t write_sparkline(char *line, size_t pos, const unsigned *samples, unsigned count,
                              bool bar_mode, bool color, int *cur_color) {
  for (unsigned col = 0; col < count; ++col) {
    unsigned pct = samples[col];
    unsigned level = plot_level_index(pct);
    unsigned heat_pct = level * 100 / 7;
    const unsigned char *glyph = sparkline_glyph_mode(bar_mode, level);
    append_glyph(line, &pos, glyph, color, cur_color, heat_pct);
  }
  return pos;
}

static size_t write_dash_header(char *line, size_t pos, unsigned width, const char *hostname,
                                const struct gpuinfo_dynamic_info *info, bool color, int *cur_color) {
  char temp[8];
  char clock[16];
  char mem[16];
  unsigned temp_value = 0;
  if (GPUINFO_DYNAMIC_FIELD_VALID(info, gpu_temp)) {
    temp_value = info->gpu_temp;
    snprintf(temp, sizeof(temp), "%u°C", info->gpu_temp);
  } else {
    snprintf(temp, sizeof(temp), "--");
  }
  if (GPUINFO_DYNAMIC_FIELD_VALID(info, gpu_clock_speed))
    snprintf(clock, sizeof(clock), "%u MHz", info->gpu_clock_speed);
  else
    snprintf(clock, sizeof(clock), "--");
  struct nvidia_memory_display mem_display = nvidia_nvml_memory_display(info);
  if (mem_display.valid)
    snprintf(mem, sizeof(mem), "%llu Gb", (unsigned long long)dash_gib_round(mem_display.used));
  else
    snprintf(mem, sizeof(mem), "--");

  size_t fixed = dgxtrace_utf8_column_count(hostname) + 3 + dgxtrace_utf8_column_count(temp) +
                 3 + dgxtrace_utf8_column_count(clock) + 3 + 1 + dgxtrace_utf8_column_count(mem);
  unsigned bar_width = width > fixed ? (unsigned)(width - fixed) : 1;
  unsigned filled = mem_display.valid
                        ? dash_mem_bar_fill(mem_display.total, mem_display.used, bar_width)
                        : 0;

  append_colored_text(line, &pos, hostname, false, cur_color, 0);
  append_text(line, &pos, " | ");
  append_colored_text(line, &pos, temp, color, cur_color, temp_value);
  append_text(line, &pos, " | ");
  append_colored_text(line, &pos, clock, false, cur_color, 0);
  append_text(line, &pos, " | ");
  for (unsigned i = 0; i < bar_width; ++i) {
    if (i < filled) {
      unsigned heat_pct = (unsigned)((unsigned long long)(i + 1) * 100 / bar_width);
      append_glyph(line, &pos, dash_bar_filled, color, cur_color, heat_pct);
    } else {
      if (color && *cur_color != -1) {
        append_text(line, &pos, heat_color_reset);
        *cur_color = -1;
      }
      memcpy(line + pos, dash_bar_empty, 3);
      pos += 3;
    }
  }
  append_text(line, &pos, " ");
  append_text(line, &pos, mem);
  return pos;
}

static size_t write_chart_line(char *line, size_t pos, const char *label, unsigned prelude_width,
                               const unsigned *samples, unsigned spark_cols, const char *value,
                               unsigned gap_cols, bool bar_mode, bool color, int *cur_color) {
  size_t label_len = strlen(label);
  append_text(line, &pos, label);
  for (size_t c = label_len; c < prelude_width; ++c)
    line[pos++] = ' ';
  pos = write_sparkline(line, pos, samples, spark_cols, bar_mode, color, cur_color);
  if (color && *cur_color != -1) {
    append_text(line, &pos, heat_color_reset);
    *cur_color = -1;
  }
  for (unsigned g = 0; g < gap_cols; ++g)
    line[pos++] = ' ';
  append_text(line, &pos, value);
  return pos;
}

int main(int argc, char **argv) {
  (void)setlocale(LC_CTYPE, "");

  opterr = 0;
  bool update_interval_option_set = false;
  int update_interval_option;
  bool all_option = false;
  bool labels_option = false;
  bool dash_option = false;
  bool bar_option = false;
  bool color_option = false;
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
    case 'D':
      dash_option = true;
      break;
    case 'b':
      bar_option = true;
      break;
    case 'C':
      color_option = true;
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
  } else if (!dash_option) {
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
  if (dash_option) {
    prelude_width = 5;
  } else {
    for (unsigned i = 0; i < num_selected; ++i) {
      unsigned len = (unsigned)strlen(dgxtrace_metrics[selected[i]].label);
      if (len > prelude_width)
        prelude_width = len;
    }
    prelude_width += 2;
  }

  char hostname[256] = "unknown";
  if (gethostname(hostname, sizeof(hostname)) != 0 || hostname[0] == '\0')
    snprintf(hostname, sizeof(hostname), "unknown");

  unsigned width = terminal_width();
  unsigned num_lines = dash_option ? 3 : num_selected;
  size_t row_stride = line_stride_factor * (size_t)width;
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

  char *rows = malloc(row_stride * (size_t)num_lines);
  unsigned *samples = malloc((size_t)width * sizeof(*samples));
  if (!rows || !samples) {
    perror("Cannot allocate memory: ");
    restore_terminal(is_tty, termios_saved, &saved_termios);
    free(rows);
    free(samples);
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
        size_t new_stride = line_stride_factor * (size_t)width;
        char *resized = realloc(rows, new_stride * (size_t)num_lines);
        unsigned *resized_samples = realloc(samples, (size_t)width * sizeof(*samples));
        if (!resized || !resized_samples) {
          signal_exit = 1;
          break;
        }
        rows = resized;
        samples = resized_samples;
        row_stride = new_stride;
      }
    }

    nvidia_nvml_refresh_dynamic_info(&dynamic_info);
    nvidia_nvml_process_merge(&dynamic_info);

    for (unsigned m = 0; m < metric_count; ++m)
      interface_ring_buffer_push(&ring, 0, m, dgxtrace_metric_percentage(&dynamic_info, m));

    for (unsigned i = 0; i < num_lines; ++i) {
      char *line = rows + row_stride * (size_t)i;
      size_t line_bytes = 0;
      int cur_color = -1;

      if (dash_option) {
        switch (i) {
        case 0:
          line_bytes = write_dash_header(line, 0, width, hostname, &dynamic_info, color_option,
                                         &cur_color);
          break;
        case 1:
        case 2: {
          unsigned metric = i == 1 ? metric_util : metric_power;
          const struct dgxtrace_metric_def *def = dgxtrace_metrics + metric;
          unsigned gap = 1;
          dgxtrace_metric_value(&dynamic_info, metric, value, sizeof(value));
          unsigned value_cols = dgxtrace_utf8_column_count(value);
          unsigned line_cols = width;
          if (line_cols < prelude_width + gap + value_cols)
            line_cols = prelude_width + gap + value_cols;
          unsigned spark_cols = line_cols - prelude_width - gap - value_cols;
          plot_populate_data(&ring, metric, spark_cols, samples);
          line_bytes = write_chart_line(line, 0, def->label, prelude_width, samples, spark_cols,
                                        value, gap, bar_option, color_option, &cur_color);
        } break;
        default:
          break;
        }
      } else if (labels_option) {
        unsigned metric = selected[i];
        const struct dgxtrace_metric_def *def = dgxtrace_metrics + metric;
        unsigned gap = 2;
        dgxtrace_metric_value(&dynamic_info, metric, value, sizeof(value));
        unsigned value_cols = dgxtrace_utf8_column_count(value);
        unsigned line_cols = width;
        if (line_cols < prelude_width + gap + value_cols)
          line_cols = prelude_width + gap + value_cols;
        unsigned spark_cols = line_cols - prelude_width - gap - value_cols;
        plot_populate_data(&ring, metric, spark_cols, samples);
        line_bytes = write_chart_line(line, 0, def->label, prelude_width, samples, spark_cols, value,
                                      gap, bar_option, color_option, &cur_color);
      } else {
        unsigned metric = selected[i];
        plot_populate_data(&ring, metric, width, samples);
        line_bytes = write_sparkline(line, 0, samples, width, bar_option, color_option, &cur_color);
      }

      finish_line(line, &line_bytes, color_option, &cur_color);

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
  free(samples);
  interface_free_ring_buffer(&ring);
  nvidia_nvml_shutdown();

  return EXIT_SUCCESS;
}
