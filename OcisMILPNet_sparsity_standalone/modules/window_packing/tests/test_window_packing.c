#include "ocis_window_packing.h"
#include <math.h>
#include <stdio.h>
#include <string.h>

#define CHECK(x) do { if (!(x)) { fprintf(stderr, "line %d: %s\n", __LINE__, #x); return 1; } } while (0)

int main(void) {
  OcisPackingWindow w[] = {{4, 1, 0}, {4, 1, 0}, {4, 1, 0}, {4, 1, 0}};
  int before[] = {0, 0, 0, 0}, bfd[4], lns[4], repeat[4];
  double flows[8];
  OcisPackingMetrics m;
  CHECK(ocis_pack_evaluate(w, 4, 8, before, flows, &m) == OCIS_PACK_OK);
  CHECK(m.peak == 4 && m.zero_slots == 4 && m.start_stop_count == 2);
  CHECK(ocis_pack_bfd(w, 4, 8, bfd) == OCIS_PACK_OK);
  CHECK(ocis_pack_evaluate(w, 4, 8, bfd, flows, &m) == OCIS_PACK_OK);
  CHECK(m.peak == 2 && m.zero_slots == 0 && m.max_ramp == 0 && m.flow_sum == 16);
  CHECK(ocis_pack_lns(w, 4, 8, 0, 400, 42, lns) == OCIS_PACK_OK);
  CHECK(ocis_pack_lns(w, 4, 8, 0, 400, 42, repeat) == OCIS_PACK_OK);
  CHECK(memcmp(lns, repeat, sizeof(lns)) == 0);
  CHECK(ocis_pack_evaluate(w, 4, 8, lns, NULL, &m) == OCIS_PACK_OK && m.peak == 2);
  before[0] = 5;
  CHECK(ocis_pack_evaluate(w, 4, 8, before, flows, &m) == OCIS_PACK_INVALID);
  w[0].duration = 9;
  CHECK(ocis_pack_bfd(w, 4, 8, bfd) == OCIS_PACK_INVALID);
  w[0].duration = 4; w[0].flow = NAN;
  CHECK(ocis_pack_bfd(w, 4, 8, bfd) == OCIS_PACK_INVALID);
  w[0].flow = 1;
  CHECK(ocis_pack_lns(w, 1, 8, 0, 50, 7, lns) == OCIS_PACK_OK);
  CHECK(ocis_pack_bfd(w, 0, 8, bfd) == OCIS_PACK_INVALID);
  puts("window packing tests passed");
  return 0;
}
