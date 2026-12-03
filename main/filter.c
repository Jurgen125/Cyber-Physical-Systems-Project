/*
 * filter.c - edge filter: median of 5, then average of 4
 */
#include "filter.h"

/* last 5 raw readings */
static int median_buffer[MEDIAN_SIZE];
static int median_count = 0;      /* how many places are filled */
static int median_next = 0;       /* where the next reading goes */

/* last 4 medians */
static int average_buffer[AVERAGE_SIZE];
static int average_count = 0;
static int average_next = 0;

void filter_reset(void)
{
  median_count = 0;
  median_next = 0;
  average_count = 0;
  average_next = 0;
}

/* Sort a small list from small to big (insertion sort, fine for 5 values) */
static void sort_list(int list[], int length)
{
  int i;
  int j;
  int temp;

  for (i = 1; i < length; i++) {
    j = i;
    while (j > 0 && list[j] < list[j - 1]) {
      temp = list[j];
      list[j] = list[j - 1];
      list[j - 1] = temp;
      j--;
    }
  }
}

/* Step 1: put the reading in the buffer and return the median */
static int median_step(int reading)
{
  int sorted[MEDIAN_SIZE];
  int i;

  median_buffer[median_next] = reading;
  median_next = median_next + 1;
  if (median_next == MEDIAN_SIZE) {
    median_next = 0;              /* go round: overwrite the oldest */
  }
  if (median_count < MEDIAN_SIZE) {
    median_count = median_count + 1;
  }

  /* copy, sort, take the middle one */
  for (i = 0; i < median_count; i++) {
    sorted[i] = median_buffer[i];
  }
  sort_list(sorted, median_count);

  if (median_count % 2 == 1) {
    return sorted[median_count / 2];
  }
  /* even number of values (only while starting up): average of the two middle ones */
  return (sorted[median_count / 2 - 1] + sorted[median_count / 2]) / 2;
}

/* Step 2: put the median in the buffer and return the average */
static int average_step(int median)
{
  int i;
  int sum = 0;

  average_buffer[average_next] = median;
  average_next = average_next + 1;
  if (average_next == AVERAGE_SIZE) {
    average_next = 0;
  }
  if (average_count < AVERAGE_SIZE) {
    average_count = average_count + 1;
  }

  for (i = 0; i < average_count; i++) {
    sum = sum + average_buffer[i];
  }
  /* + count/2 so the division rounds instead of cutting off */
  return (sum + average_count / 2) / average_count;
}

int filter_add(int distance_mm)
{
  int median = median_step(distance_mm);
  return average_step(median);
}
