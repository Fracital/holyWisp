#ifndef HOLYWISP_OPS_HW_TOP_H
#define HOLYWISP_OPS_HW_TOP_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Pure helper: compute CPU utilization percentage [0.0, 100.0] from deltas. */
double hw_top_calc_cpu_pct(uint64_t total_delta, uint64_t idle_delta);

/* Interactive btop-inspired system and holyWisp monitor (`holywisp top` / `live`). */
int hw_ops_top(int argc, char **argv);

#ifdef __cplusplus
}
#endif

#endif /* HOLYWISP_OPS_HW_TOP_H */
