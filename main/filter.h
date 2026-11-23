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
#include <string.h>

#define MEDIAN_WINDOW   5
#define AVG_WINDOW      4

typedef struct {
  /* mBuf stores recent distances for median filtering.
   * mCount tells us how many positions contain real samples.
   * mHead points to the next position to replace. */
  int16_t mBuf[MEDIAN_WINDOW];
  uint8_t mCount, mHead;

  /* aBuf stores recent median results for moving-average filtering.
   * aSum makes the average fast without repeatedly adding all four values. */
  int16_t aBuf[AVG_WINDOW];
  uint8_t aCount, aHead;
  int32_t aSum;
} filter_t;

static inline void filter_reset(filter_t *f)
{
  /* Zeroing all values makes startup and recovery begin with no old samples. */
  memset(f, 0, sizeof(*f));
}

/* Push one valid sample, get the filtered value back. */
static inline int16_t filter_push(filter_t *f, int16_t x)
{
  /* Stage 1 removes isolated spikes.
   * Example: [10, 11, 200, 12, 11] becomes 11 rather than trusting 200. */
  f->mBuf[f->mHead] = x;
  f->mHead = (uint8_t)((f->mHead + 1) % MEDIAN_WINDOW);
  if (f->mCount < MEDIAN_WINDOW) {
    f->mCount++;
  }

  int16_t t[MEDIAN_WINDOW];
  uint8_t n = f->mCount;

  /* Copy the used samples into a temporary array so the stored ring buffer
   * and the insertion order used for sorting are kept separate. */
  for (uint8_t i = 0; i < n; i++) {
    t[i] = f->mBuf[i];
  }
  for (uint8_t i = 1; i < n; i++) {
    for (uint8_t j = i; j > 0 && t[j] < t[j - 1]; j--) {
      int16_t temp = t[j];
      t[j] = t[j - 1];
      t[j - 1] = temp;
    }
  }
  const int16_t med = (int16_t)(((int32_t)t[(n - 1) / 2] + t[n / 2]) / 2);

  /* ---- stage 2: moving average of the last AVG_WINDOW medians ---- */
  if (f->aCount == AVG_WINDOW) {
    f->aSum -= f->aBuf[f->aHead];
  } else {
    f->aCount++;
  }
  f->aBuf[f->aHead] = med;
  f->aSum += med;
  f->aHead = (uint8_t)((f->aHead + 1) % AVG_WINDOW);

  return (int16_t)((f->aSum + f->aCount / 2) / f->aCount);   /* rounded */
}

#endif /* FLOWSTATE_FILTER_H */
