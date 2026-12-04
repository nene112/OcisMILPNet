#ifndef OCIS_WINDOW_PACKING_H
#define OCIS_WINDOW_PACKING_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* One constant-flow, indivisible window. Times are integer slots relative
   to the beginning of the common horizon. */
typedef struct {
  int duration;
  double flow;
  int original_start;
} OcisPackingWindow;

typedef struct {
  double peak;
  double max_ramp;
  double min_flow;
  double flow_sum;
  int zero_slots;
  int start_stop_count;
} OcisPackingMetrics;

enum { OCIS_PACK_OK = 0, OCIS_PACK_INVALID = 1, OCIS_PACK_NO_MEMORY = 2 };

/* All output arrays must hold count or horizon elements, respectively.
   flow_by_slot may be NULL. No hydraulic or delivery-time constraints are
   imposed. Functions return OCIS_PACK_INVALID on invalid inputs. */
int ocis_pack_evaluate(const OcisPackingWindow *windows, size_t count,
                       int horizon, const int *starts,
                       double *flow_by_slot, OcisPackingMetrics *metrics);

/* Descending flow*duration; lexicographically minimize peak, maximum ramp,
   and distance from original_start. Ties retain the earliest start. */
int ocis_pack_bfd(const OcisPackingWindow *windows, size_t count,
                  int horizon, int *starts);

/* BFD followed by randomized moves/swaps. Lexicographic score: zero slots,
   total starts/stops, peak, maximum ramp, and minimum-flow deficit. Thus
   min_flow is a soft, last-priority preference, not a hard constraint.
   Seed and iteration count make the result reproducible within this C API. */
int ocis_pack_lns(const OcisPackingWindow *windows, size_t count,
                  int horizon, double min_flow, unsigned int iterations,
                  uint32_t seed, int *starts);

#ifdef __cplusplus
}
#endif
#endif
