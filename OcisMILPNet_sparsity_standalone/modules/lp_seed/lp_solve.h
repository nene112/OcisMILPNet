#ifndef OCIS_LP_SEED_LP_SOLVE_H
#define OCIS_LP_SEED_LP_SOLVE_H

// LP/LP-relaxation solving through the HiGHS C API, standing in for
// scipy.optimize.linprog(method='highs') used by tools/lp_seed/lp_lib.py.

#include <string>
#include <vector>

#include "lp_parse.h"

namespace ocis_lp_seed {

enum class SolveStatus { kOptimal = 0, kInfeasible = 2, kUnbounded = 3, kOther = 4 };

struct LpSolution {
  SolveStatus status = SolveStatus::kOther;
  double objective = 0.0;
  std::vector<double> x;  // one entry per column, empty unless optimal
  int highs_model_status = -1;
};

struct LpSolveOptions {
  bool output_flag = false;
  double time_limit = 0.0;  // 0 -> solver default
  // When non-empty, overrides the parsed bounds (size must equal #columns).
  std::vector<double> lower_override;
  std::vector<double> upper_override;
};

bool highs_linked();

// Solves the model. Returns false only when HiGHS itself cannot be driven
// (model rejection); an infeasible or unbounded model still returns true with
// the matching status.
bool solve_lp(const LpModel& model, const LpSolveOptions& options, LpSolution& out,
              std::string& error);

}  // namespace ocis_lp_seed

#endif  // OCIS_LP_SEED_LP_SOLVE_H
