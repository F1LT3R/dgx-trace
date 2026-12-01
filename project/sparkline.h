#ifndef DGXTRACE_SPARKLINE_H__
#define DGXTRACE_SPARKLINE_H__

#include <stdbool.h>
#include <stdint.h>

enum sparkline_level {
  sparkline_level_1_8 = 0,
  sparkline_level_2_8,
  sparkline_level_3_8,
  sparkline_level_4_8,
  sparkline_level_5_8,
  sparkline_level_6_8,
  sparkline_level_7_8,
  sparkline_level_full,
};

static const unsigned char sparkline_ramp[8][3] = {
    {0xE2, 0x96, 0x81},
    {0xE2, 0x96, 0x82},
    {0xE2, 0x96, 0x83},
    {0xE2, 0x96, 0x84},
    {0xE2, 0x96, 0x85},
    {0xE2, 0x96, 0x86},
    {0xE2, 0x96, 0x87},
    {0xE2, 0x96, 0x88},
};

static const unsigned char sparkline_ramp_bar[8][3] = {
    {0xE2, 0x96, 0x8F},
    {0xE2, 0x96, 0x8E},
    {0xE2, 0x96, 0x8D},
    {0xE2, 0x96, 0x8C},
    {0xE2, 0x96, 0x8B},
    {0xE2, 0x96, 0x8A},
    {0xE2, 0x96, 0x89},
    {0xE2, 0x96, 0x88},
};

static inline const unsigned char *sparkline_glyph(unsigned level_index) {
  if (level_index > 7)
    level_index = 7;
  return sparkline_ramp[level_index];
}

static inline const unsigned char *sparkline_glyph_bar(unsigned level_index) {
  if (level_index > 7)
    level_index = 7;
  return sparkline_ramp_bar[level_index];
}

static inline const unsigned char *sparkline_glyph_mode(bool bar_mode, unsigned level_index) {
  if (bar_mode)
    return sparkline_glyph_bar(level_index);
  return sparkline_glyph(level_index);
}

#endif // DGXTRACE_SPARKLINE_H__
