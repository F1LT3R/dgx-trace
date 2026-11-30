#include "interface_ring_buffer.h"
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
                                 "  -d --delay                : Select the refresh rate (1 == 0.1s)\n"
                                 "  -v --version              : Print the version and exit\n"
                                 "  -h --help                 : Print help and exit\n";

static const char versionString[] = "svtop version 0.1.0";

static const struct option long_opts[] = {
    {.name = "delay", .has_arg = required_argument, .flag = NULL, .val = 'd'},
    {.name = "version", .has_arg = no_argument, .flag = NULL, .val = 'v'},
    {.name = "help", .has_arg = no_argument, .flag = NULL, .val = 'h'},
    {0, 0, 0, 0},
};

static const char opts[] = "hd:v";

static unsigned terminal_width(void) {
  struct winsize ws;
  if (ioctl(STDOUT_FILENO, TIOCGWINSZ, &ws) == 0 && ws.ws_col > 0)
    return ws.ws_col;
  return 80;
}

int main(int argc, char **argv) {
  (void)setlocale(LC_CTYPE, "");

  opterr = 0;
  bool update_interval_option_set = false;
  int update_interval_option;
  while (true) {
    int optchar = getopt_long(argc, argv, opts, long_opts, NULL);
    if (optchar == -1)
      break;
    switch (optchar) {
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
    fprintf(stderr, "svtop needs a UTF-8 locale to draw the sparkline\n");
    return EXIT_FAILURE;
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
    fprintf(stderr, "svtop: %s\n", nvidia_nvml_last_error_string());
    return EXIT_FAILURE;
  }
  if (allDevCount == 0) {
    fprintf(stdout, "No GPU to monitor.\n");
    return EXIT_SUCCESS;
  }

  unsigned width = terminal_width();
  interface_ring_buffer ring;
  interface_alloc_ring_buffer(1, 1, width, &ring);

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

  char *row = malloc(3 * (size_t)width);
  if (!row) {
    perror("Cannot allocate memory: ");
    if (is_tty && termios_saved)
      tcsetattr(STDOUT_FILENO, TCSANOW, &saved_termios);
    if (is_tty)
      fputs("\x1b[?7h\x1b[?25h\n", stdout);
    interface_free_ring_buffer(&ring);
    nvidia_nvml_shutdown();
    return EXIT_FAILURE;
  }

  struct gpuinfo_dynamic_info dynamic_info;

  while (!signal_exit) {
    if (signal_resize_win || signal_cont_received) {
      signal_resize_win = 0;
      signal_cont_received = 0;
      unsigned new_width = terminal_width();
      if (new_width != width) {
        width = new_width;
        char *resized = realloc(row, 3 * (size_t)width);
        if (!resized) {
          signal_exit = 1;
          break;
        }
        row = resized;
      }
    }

    nvidia_nvml_refresh_dynamic_info(&dynamic_info);

    unsigned data_val = 0;
    if (GPUINFO_DYNAMIC_FIELD_VALID(&dynamic_info, gpu_util_rate))
      data_val = dynamic_info.gpu_util_rate;
    interface_ring_buffer_push(&ring, 0, 0, data_val);

    unsigned stored = interface_ring_buffer_data_stored(&ring, 0, 0);
    for (unsigned col = 0; col < width; ++col) {
      unsigned age = width - 1 - col;
      unsigned value = stored > age ? interface_ring_buffer_get(&ring, 0, 0, stored - 1 - age)
                                    : interface_ring_buffer_get(&ring, 0, 0, 0);
      memcpy(row + 3 * (size_t)col, sparkline_glyph(value), 3);
    }

    if (is_tty)
      fputs("\x1b[G", stdout);
    fwrite(row, 1, 3 * (size_t)width, stdout);
    fflush(stdout);

#if _POSIX_C_SOURCE >= 199309L
    struct timespec tv = {.tv_sec = update_interval_option / 1000,
                          .tv_nsec = (update_interval_option % 1000) * 1000000};
    nanosleep(&tv, &tv);
#else
    int sec = update_interval_option / 1000;
    sleep(sec > 0 ? sec : 1);
#endif
  }

  if (is_tty && termios_saved)
    tcsetattr(STDOUT_FILENO, TCSANOW, &saved_termios);
  if (is_tty)
    fputs("\x1b[?7h\x1b[?25h\n", stdout);
  free(row);
  interface_free_ring_buffer(&ring);
  nvidia_nvml_shutdown();

  return EXIT_SUCCESS;
}
