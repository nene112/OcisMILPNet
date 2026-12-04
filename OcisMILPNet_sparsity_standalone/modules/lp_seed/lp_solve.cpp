#include "lp_solve.h"

#include <algorithm>
#include <cmath>
#include <limits>

#ifdef OCIS_HAVE_HIGHS
#include "interfaces/highs_c_api.h"
#endif

namespace ocis_lp_seed {
namespace {
constexpr double kInf = std::numeric_limits<double>::infinity();

#ifdef OCIS_HAVE_HIGHS
// HiGHS C API constants (see highs_c_api.h / HighsModelStatus).
constexpr HighsInt kFormatRowwise = 2;
constexpr HighsInt kSenseMinimize = 1;
constexpr int kModelOptimal = 7;
constexpr int kModelInfeasible = 8;
constexpr int kModelUnboundedOrInfeasible = 9;
constexpr int kModelUnbounded = 10;
#endif

}  // namespace

bool highs_linked() {
#ifdef OCIS_HAVE_HIGHS
  return true;
#else
  return false;
#endif
}

bool solve_lp(const LpModel& model, const LpSolveOptions& options, LpSolution& out,
              std::string& error) {
  out = LpSolution{};
  error.clear();
#ifndef OCIS_HAVE_HIGHS
  (void)model;
  (void)options;
  error = "HiGHS not linked at build time (OCIS_HAVE_HIGHS undefined)";
  return false;
#else
  const int ncol = static_cast<int>(model.varnames.size());
  if (ncol <= 0) {
    error = "model has no columns";
    return false;
  }

  // Compact the rows: lp_lib.parse drops a constraint whose body has no terms,
  // so they must not occupy a matrix row here either.
  std::vector<int> row_of;      // original constraint index -> compact row
  std::vector<int> origin;      // compact row -> original constraint index
  row_of.assign(model.constraints.size(), -1);
  for (std::size_t k = 0; k < model.constraints.size(); ++k) {
    if (model.constraints[k].terms.empty()) continue;
    row_of[k] = static_cast<int>(origin.size());
    origin.push_back(static_cast<int>(k));
  }
  const int nrow = static_cast<int>(origin.size());

  std::vector<HighsInt> astart(static_cast<std::size_t>(nrow) + 1, 0);
  std::vector<HighsInt> aindex;
  std::vector<double> avalue;
  std::vector<double> rowlower(static_cast<std::size_t>(nrow), -kInf);
  std::vector<double> rowupper(static_cast<std::size_t>(nrow), kInf);

  std::size_t nnz = 0;
  for (const LpConstraint& c : model.constraints) nnz += c.terms.size();
  aindex.reserve(nnz);
  avalue.reserve(nnz);

  for (int r = 0; r < nrow; ++r) {
    const LpConstraint& c = model.constraints[static_cast<std::size_t>(origin[r])];
    astart[static_cast<std::size_t>(r)] = static_cast<HighsInt>(aindex.size());
    for (const auto& term : c.terms) {
      aindex.push_back(static_cast<HighsInt>(term.first));
      avalue.push_back(term.second);
    }
    // The parser already negated ">=" rows, so their bound is -rhs.
    if (c.sense == '=') {
      rowlower[static_cast<std::size_t>(r)] = c.rhs;
      rowupper[static_cast<std::size_t>(r)] = c.rhs;
    } else if (c.sense == '>') {
      rowupper[static_cast<std::size_t>(r)] = -c.rhs;
    } else {
      rowupper[static_cast<std::size_t>(r)] = c.rhs;
    }
  }
  astart[static_cast<std::size_t>(nrow)] = static_cast<HighsInt>(aindex.size());

  const bool override_bounds =
      !options.lower_override.empty() && !options.upper_override.empty();
  if (override_bounds &&
      (static_cast<int>(options.lower_override.size()) != ncol ||
       static_cast<int>(options.upper_override.size()) != ncol)) {
    error = "bound override size does not match column count";
    return false;
  }

  void* h = Highs_create();
  if (h == nullptr) {
    error = "Highs_create failed";
    return false;
  }
  struct Guard {
    void* p;
    ~Guard() { Highs_destroy(p); }
  } guard{h};

  Highs_setBoolOptionValue(h, "output_flag", options.output_flag ? 1 : 0);
  if (options.time_limit > 0.0) {
    Highs_setDoubleOptionValue(h, "time_limit", options.time_limit);
  }

  const double* collower =
      override_bounds ? options.lower_override.data() : model.lower.data();
  const double* colupper =
      override_bounds ? options.upper_override.data() : model.upper.data();

  const HighsInt pass = Highs_passLp(
      h, static_cast<HighsInt>(ncol), static_cast<HighsInt>(nrow),
      static_cast<HighsInt>(aindex.size()), kFormatRowwise, kSenseMinimize, 0.0,
      model.c.data(), collower, colupper, rowlower.data(), rowupper.data(),
      astart.data(), aindex.data(), avalue.data());
  if (pass != 0) {
    error = "Highs_passLp failed (status " + std::to_string(static_cast<int>(pass)) + ")";
    return false;
  }

  const HighsInt run = Highs_run(h);
  const int model_status = static_cast<int>(Highs_getModelStatus(h));
  out.highs_model_status = model_status;

  if (model_status == kModelOptimal) {
    out.status = SolveStatus::kOptimal;
    out.objective = Highs_getObjectiveValue(h);
    out.x.assign(static_cast<std::size_t>(ncol), 0.0);
    Highs_getSolution(h, out.x.data(), nullptr, nullptr, nullptr);
    return true;
  }
  if (model_status == kModelInfeasible) {
    out.status = SolveStatus::kInfeasible;
    return true;
  }
  if (model_status == kModelUnbounded || model_status == kModelUnboundedOrInfeasible) {
    out.status = SolveStatus::kUnbounded;
    return true;
  }
  error = "HiGHS run=" + std::to_string(static_cast<int>(run)) +
          " model_status=" + std::to_string(model_status);
  out.status = SolveStatus::kOther;
  return false;
#endif
}

}  // namespace ocis_lp_seed
