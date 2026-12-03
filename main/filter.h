/*
 * filter.h - edge filter for the distance measurements
 *
 * Step 1: median of the last 5 readings   -> removes single wrong readings
 *         (example: 120, 121, 900, 119, 120 -> 120, the 900 is ignored)
 * Step 2: average of the last 4 medians   -> removes the small noise
 *
 * Delay: about 0.35 s, so the reaction stays well within the 1 s of N2.
 */
#ifndef FILTER_H
#define FILTER_H

#ifdef __cplusplus
extern "C" {
#endif

#define MEDIAN_SIZE   5
#define AVERAGE_SIZE  4

/* Forget all old readings (at start-up and after a sensor fault). */
void filter_reset(void);

/* Add one valid distance (mm) and get the filtered distance (mm) back. */
int filter_add(int distance_mm);

#ifdef __cplusplus
}
#endif

#endif /* FILTER_H */
