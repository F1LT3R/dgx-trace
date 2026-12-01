#include "plot.h"

#include <math.h>
#include <stdbool.h>
#include <tgmath.h>

static const double PLOT_LEVEL_ROWS = 7.0;

double plot_clamp_percentage(double value) {
  if (!isfinite(value) || value < 0.)
    return 0.;
  if (value > 100.)
    return 100.;
  return value;
}

int data_level(double rows, double data, double increment) {
  return (int)(rows - round(plot_clamp_percentage(data) / increment));
}

unsigned plot_level_index(unsigned percentage) {
  int level_from_top = data_level(PLOT_LEVEL_ROWS, (double)percentage, 100.0 / PLOT_LEVEL_ROWS);
  if (level_from_top < 0)
    level_from_top = 0;
  if (level_from_top > 7)
    level_from_top = 7;
  return (unsigned)(7 - level_from_top);
}

void plot_populate_data(const interface_ring_buffer *ring, unsigned metric, unsigned count, unsigned *data) {
  unsigned stored = interface_ring_buffer_data_stored(ring, 0, metric);
  for (unsigned j = 0; j < count; ++j) {
    unsigned index = stored > j + 1 ? stored - j - 1 : 0;
    data[count - j - 1] = interface_ring_buffer_get(ring, 0, metric, index);
  }
}
