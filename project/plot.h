#ifndef DGXTRACE_PLOT_H__
#define DGXTRACE_PLOT_H__

#include "interface_ring_buffer.h"

double plot_clamp_percentage(double value);

int data_level(double rows, double data, double increment);

unsigned plot_level_index(unsigned percentage);

void plot_populate_data(const interface_ring_buffer *ring, unsigned metric, unsigned count, unsigned *data);

#endif // DGXTRACE_PLOT_H__
