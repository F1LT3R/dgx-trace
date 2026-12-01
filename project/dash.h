#ifndef DGXTRACE_DASH_H__
#define DGXTRACE_DASH_H__

static const unsigned char dash_bar_filled[3] = {0xE2, 0x96, 0x88};
static const unsigned char dash_bar_empty[3] = {0xE2, 0x96, 0x81};

static unsigned dash_mem_bar_fill(unsigned long long total, unsigned long long used, unsigned width) {
  if (total == 0 || width == 0)
    return 0;
  if (used > total)
    used = total;
  unsigned filled = (unsigned)((used * (unsigned long long)width + total / 2) / total);
  if (filled > width)
    filled = width;
  return filled;
}

static unsigned long long dash_gib_round(unsigned long long total_bytes) {
  const unsigned long long gib = 1ULL << 30;
  return (total_bytes + gib / 2) / gib;
}

#endif // DGXTRACE_DASH_H__
