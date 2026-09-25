#pragma once

#include <atomic>
#include <cstdint>

/** Thread-safe SCIP/IRL snapshot. Host polls via ocis_get_status_json.
 *  SCIP getters run only on the solve thread (event handler / SCIPsolve). */
struct OcisSolveProgress {
  std::atomic<int> phase{0};  /* 0 idle, 1 loaded, 2 solving, 3 completed, 4 failed */
  std::atomic<int> busy{0};
  std::atomic<int> scip_status{0};
  std::atomic<long long> nodes{0};
  std::atomic<long long> nodes_limit{-1};
  std::atomic<long long> lp_iterations{0};
  std::atomic<long long> lp_iteration_limit{-1};
  std::atomic<double> time_sec{0};
  std::atomic<double> time_limit{-1};
  std::atomic<double> wall_sec{0};
  std::atomic<long long> wall_start_ms{0};
  std::atomic<int> solve_call{0};
  std::atomic<int> solve_call_limit{0};
  std::atomic<int> solve_call_limit_locked{0};
  std::atomic<int> nsols{0};
  std::atomic<double> primal_bound{0};
};

inline thread_local OcisSolveProgress* g_ocis_progress = nullptr;

inline void ocis_progress_bind(OcisSolveProgress* progress) {
  g_ocis_progress = progress;
}

inline void ocis_progress_unbind() {
  g_ocis_progress = nullptr;
}

inline OcisSolveProgress* ocis_progress_get() {
  return g_ocis_progress;
}

inline void ocis_progress_raise_solve_call_limit(int limit) {
  OcisSolveProgress* progress = g_ocis_progress;
  if (progress == nullptr || limit <= 0) return;
  if (progress->solve_call_limit_locked.load(std::memory_order_relaxed) != 0) {
    return;
  }
  const int current = progress->solve_call_limit.load(std::memory_order_relaxed);
  if (limit > current) {
    progress->solve_call_limit.store(limit, std::memory_order_relaxed);
  }
}

inline bool ocis_progress_solve_call_limit_reached() {
  OcisSolveProgress* progress = g_ocis_progress;
  if (progress == nullptr) return false;
  const int limit = progress->solve_call_limit.load(std::memory_order_relaxed);
  if (limit <= 0) return false;
  return progress->solve_call.load(std::memory_order_relaxed) >= limit;
}

inline const char* ocis_progress_phase_name(int phase) {
  switch (phase) {
    case 1: return "loaded";
    case 2: return "solving";
    case 3: return "completed";
    case 4: return "failed";
    default: return "idle";
  }
}
