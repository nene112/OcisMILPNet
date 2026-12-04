#include "ocis_window_packing.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

typedef struct { size_t index; double area; } Order;

static int validate(const OcisPackingWindow *w, size_t n, int horizon) {
  size_t i;
  if (!w || !n || horizon <= 0 || n > SIZE_MAX / sizeof(Order) ||
      n > SIZE_MAX / sizeof(int) || (size_t)horizon > SIZE_MAX / sizeof(double))
    return OCIS_PACK_INVALID;
  for (i = 0; i < n; ++i) {
    if (w[i].duration <= 0 || w[i].duration > horizon ||
        !isfinite(w[i].flow) || w[i].flow < 0 ||
        !isfinite(w[i].flow * w[i].duration) ||
        w[i].original_start < 0 || w[i].original_start > horizon - w[i].duration)
      return OCIS_PACK_INVALID;
  }
  return OCIS_PACK_OK;
}

static int order_compare(const void *a, const void *b) {
  const Order *x = (const Order *)a, *y = (const Order *)b;
  if (x->area > y->area) return -1;
  if (x->area < y->area) return 1;
  return x->index < y->index ? -1 : x->index > y->index;
}

static void metrics_from_flow(const double *q, int horizon, OcisPackingMetrics *m) {
  int t, on = 0;
  memset(m, 0, sizeof(*m));
  m->min_flow = q[0];
  for (t = 0; t < horizon; ++t) {
    int next_on = q[t] > 1e-9;
    if (next_on != on) ++m->start_stop_count;
    on = next_on;
    if (!on) ++m->zero_slots;
    if (q[t] > m->peak) m->peak = q[t];
    if (q[t] < m->min_flow) m->min_flow = q[t];
    m->flow_sum += q[t];
    if (t && fabs(q[t] - q[t - 1]) > m->max_ramp)
      m->max_ramp = fabs(q[t] - q[t - 1]);
  }
}

static void build_flow(const OcisPackingWindow *w, size_t n, int horizon,
                       const int *starts, double *q) {
  size_t i;
  memset(q, 0, (size_t)horizon * sizeof(*q));
  for (i = 0; i < n; ++i) {
    int t;
    for (t = starts[i]; t < starts[i] + w[i].duration; ++t) q[t] += w[i].flow;
  }
}

int ocis_pack_evaluate(const OcisPackingWindow *w, size_t n, int horizon,
                       const int *starts, double *output, OcisPackingMetrics *m) {
  size_t i;
  double *q;
  int status = validate(w, n, horizon);
  if (status != OCIS_PACK_OK || !starts || !m) return OCIS_PACK_INVALID;
  for (i = 0; i < n; ++i)
    if (starts[i] < 0 || starts[i] > horizon - w[i].duration) return OCIS_PACK_INVALID;
  q = output ? output : (double *)malloc((size_t)horizon * sizeof(*q));
  if (!q) return OCIS_PACK_NO_MEMORY;
  build_flow(w, n, horizon, starts, q);
  metrics_from_flow(q, horizon, m);
  if (!output) free(q);
  return OCIS_PACK_OK;
}

int ocis_pack_bfd(const OcisPackingWindow *w, size_t n, int horizon, int *starts) {
  size_t i;
  Order *order;
  double *q, *trial;
  int status = validate(w, n, horizon);
  if (status != OCIS_PACK_OK || !starts) return OCIS_PACK_INVALID;
  order = (Order *)malloc(n * sizeof(*order));
  q = (double *)calloc((size_t)horizon, sizeof(*q));
  trial = (double *)malloc((size_t)horizon * sizeof(*trial));
  if (!order || !q || !trial) { free(order); free(q); free(trial); return OCIS_PACK_NO_MEMORY; }
  for (i = 0; i < n; ++i) { order[i].index = i; order[i].area = w[i].flow * w[i].duration; }
  qsort(order, n, sizeof(*order), order_compare);
  for (i = 0; i < n; ++i) {
    size_t z = order[i].index;
    int s, best = 0, best_dist = 0;
    double best_peak = 0, best_ramp = 0;
    for (s = 0; s <= horizon - w[z].duration; ++s) {
      int t, dist = abs(s - w[z].original_start);
      OcisPackingMetrics m;
      double peak, ramp;
      memcpy(trial, q, (size_t)horizon * sizeof(*trial));
      for (t = s; t < s + w[z].duration; ++t) trial[t] += w[z].flow;
      metrics_from_flow(trial, horizon, &m);
      peak = round(m.peak * 1e6); ramp = round(m.max_ramp * 1e6);
      if (!s || peak < best_peak || (peak == best_peak &&
          (ramp < best_ramp || (ramp == best_ramp && dist < best_dist)))) {
        best = s; best_peak = peak; best_ramp = ramp; best_dist = dist;
      }
    }
    starts[z] = best;
    for (s = best; s < best + w[z].duration; ++s) q[s] += w[z].flow;
  }
  free(order); free(q); free(trial);
  return OCIS_PACK_OK;
}

static uint32_t next_random(uint32_t *state) {
  uint32_t x = *state;
  x ^= x << 13; x ^= x >> 17; x ^= x << 5;
  *state = x;
  return x;
}

static int score_better(const OcisPackingMetrics *a, const OcisPackingMetrics *b, double min_flow) {
  double a_peak, b_peak, a_ramp, b_ramp, a_pen, b_pen;
  if (a->zero_slots != b->zero_slots) return a->zero_slots < b->zero_slots;
  if (a->start_stop_count != b->start_stop_count) return a->start_stop_count < b->start_stop_count;
  a_peak = round(a->peak * 1e4); b_peak = round(b->peak * 1e4);
  if (a_peak != b_peak) return a_peak < b_peak;
  a_ramp = round(a->max_ramp * 1e4); b_ramp = round(b->max_ramp * 1e4);
  if (a_ramp != b_ramp) return a_ramp < b_ramp;
  a_pen = fmax(0.0, min_flow - a->min_flow);
  b_pen = fmax(0.0, min_flow - b->min_flow);
  return a_pen < b_pen;
}

int ocis_pack_lns(const OcisPackingWindow *w, size_t n, int horizon,
                  double min_flow, unsigned int iterations, uint32_t seed, int *starts) {
  int status;
  int *candidate;
  double *q;
  OcisPackingMetrics current, next;
  uint32_t rng = seed ? seed : UINT32_C(0x9e3779b9);
  unsigned int iteration;
  if (!isfinite(min_flow) || min_flow < 0) return OCIS_PACK_INVALID;
  status = ocis_pack_bfd(w, n, horizon, starts);
  if (status != OCIS_PACK_OK) return status;
  candidate = (int *)malloc(n * sizeof(*candidate));
  q = (double *)malloc((size_t)horizon * sizeof(*q));
  if (!candidate || !q) { free(candidate); free(q); return OCIS_PACK_NO_MEMORY; }
  build_flow(w, n, horizon, starts, q); metrics_from_flow(q, horizon, &current);
  for (iteration = 0; iteration < iterations; ++iteration) {
    size_t a = next_random(&rng) % n;
    memcpy(candidate, starts, n * sizeof(*candidate));
    if (n == 1 || (next_random(&rng) & 1u) == 0) {
      candidate[a] = (int)(next_random(&rng) % (uint32_t)(horizon - w[a].duration + 1));
    } else {
      size_t b = next_random(&rng) % (n - 1);
      int t;
      if (b >= a) ++b;
      t = candidate[a]; candidate[a] = candidate[b]; candidate[b] = t;
      if (candidate[a] > horizon - w[a].duration) candidate[a] = horizon - w[a].duration;
      if (candidate[b] > horizon - w[b].duration) candidate[b] = horizon - w[b].duration;
    }
    build_flow(w, n, horizon, candidate, q); metrics_from_flow(q, horizon, &next);
    if (score_better(&next, &current, min_flow)) {
      memcpy(starts, candidate, n * sizeof(*starts)); current = next;
    }
  }
  free(candidate); free(q);
  return OCIS_PACK_OK;
}
