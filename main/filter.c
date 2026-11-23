/*
 * FlowState - edge filter implementation
 *
 * Stage 1 removes isolated spikes with a median of five samples.
 * Stage 2 smooths the median values with a moving average of four values.
 */
#include "filter.h"
#include <string.h>

void filter_reset(filter_t *f)
{
  /* Zeroing all values makes startup and recovery begin with no old samples. */
  memset(f, 0, sizeof(*f));
}

int16_t filter_push(filter_t *f, int16_t x)
{
  /* Stage 1 removes isolated spikes.
   * Example: [10, 11, 200, 12, 11] becomes 11 rather than trusting 200. */
  f->mBuf[f->mHead] = x;
  f->mHead = (uint8_t)((f->mHead + 1) % MEDIAN_WINDOW);
  if (f->mCount < MEDIAN_WINDOW) {
    f->mCount++;
  }

  int16_t sorted[MEDIAN_WINDOW];
  uint8_t count = f->mCount;

  /* Copy only the used samples into a temporary array. */
  for (uint8_t i = 0; i < count; i++) {
    sorted[i] = f->mBuf[i];
  }

  /* Sort the temporary values from smallest to largest. */
  for (uint8_t i = 1; i < count; i++) {
    for (uint8_t j = i; j > 0 && sorted[j] < sorted[j - 1]; j--) {
      int16_t temp = sorted[j];
      sorted[j] = sorted[j - 1];
      sorted[j - 1] = temp;
    }
  }

  const int16_t median = (int16_t)(
    ((int32_t)sorted[(count - 1) / 2] + sorted[count / 2]) / 2
  );

  /* Stage 2 averages the last four median values.
   * The sum is updated instead of repeatedly adding all four values. */
  if (f->aCount == AVG_WINDOW) {
    f->aSum -= f->aBuf[f->aHead];
  } else {
    f->aCount++;
  }

  f->aBuf[f->aHead] = median;
  f->aSum += median;
  f->aHead = (uint8_t)((f->aHead + 1) % AVG_WINDOW);

  /* Rounded division gives a stable integer result. */
  return (int16_t)((f->aSum + f->aCount / 2) / f->aCount);
}
