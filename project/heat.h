#ifndef DGXTRACE_HEAT_H__
#define DGXTRACE_HEAT_H__

enum heat_color {
  heat_color_bright_red = 0,
  heat_color_red,
  heat_color_magenta,
  heat_color_bright_magenta,
  heat_color_cyan,
  heat_color_bright_cyan,
  heat_color_blue,
  heat_color_count,
};

static const char *const heat_color_codes[heat_color_count] = {
    "\x1b[91m",
    "\x1b[31m",
    "\x1b[35m",
    "\x1b[95m",
    "\x1b[36m",
    "\x1b[96m",
    "\x1b[34m",
};

static const char heat_color_reset[] = "\x1b[0m";

static unsigned heat_color_index(unsigned pct) {
  if (pct > 100)
    pct = 100;
  if (pct >= 86)
    return heat_color_bright_red;
  if (pct >= 72)
    return heat_color_red;
  if (pct >= 58)
    return heat_color_magenta;
  if (pct >= 44)
    return heat_color_bright_magenta;
  if (pct >= 30)
    return heat_color_cyan;
  if (pct >= 15)
    return heat_color_bright_cyan;
  return heat_color_blue;
}

#endif // DGXTRACE_HEAT_H__
