/*
 * FlowState - edge filter
 *
 * Stage 1: median of the last 5 samples   (removes single-sample spikes)
 * Stage 2: moving average of the last 4 medians
 *            y[n] = (m[n] + m[n-1] + m[n-2] + m[n-3]) / 4
 *
 * Hardware independent: only integer maths, 26 bytes of RAM.
 *
 * Cost (100 ms sample period):
 *   - median-5 delay          : 2 samples  = 0.2 s
 *   - moving-average delay    : 1.5 samples = 0.15 s
 *   - step response           : 95 % after 6 samples = 0.6 s (PC test), plus up
 *                               to one 0.1 s sample period; fits the 1 s limit in N2
 * While the buffers are still filling (start-up, after a reset) the filter
 * uses as many samples as it has.
 */
#ifndef FLOWSTATE_FILTER_H
#define FLOWSTATE_FILTER_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define MEDIAN_WINDOW   5
#define AVG_WINDOW      4

typedef struct {
  /* mBuf stores recent distances for median filtering.
   * mCount tells us how many positions contain real samples.
   * mHead points to the next position to replace. */
  int16_t mBuf[MEDIAN_WINDOW];
  uint8_t mCount;
  uint8_t mHead;

  /* aBuf stores recent median results for moving-average filtering.
   * aSum makes the average fast without repeatedly adding all four values. */
  int16_t aBuf[AVG_WINDOW];
  uint8_t aCount;
  uint8_t aHead;
  int32_t aSum;
} filter_t;

/* Clear all stored samples before startup or recovery. */
void filter_reset(filter_t *f);

/* Add one valid distance sample and return the filtered distance. */
int16_t filter_push(filter_t *f, int16_t x);

#ifdef __cplusplus
}
#endif

#endif /* FLOWSTATE_FILTER_H */
