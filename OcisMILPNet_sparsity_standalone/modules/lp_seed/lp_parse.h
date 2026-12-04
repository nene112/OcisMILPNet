#ifndef OCIS_LP_SEED_LP_PARSE_H
#define OCIS_LP_SEED_LP_PARSE_H

// Faithful C++ port of tools/lp_seed/lp_lib.parse: reads a SCIP ".lp" dump and
// produces the same column order, objective vector, constraint matrix and
// variable bounds that the Python reference produces.

#include <cstddef>
#include <string>
#include <unordered_map>
#include <vector>

namespace ocis_lp_seed {

// One parsed constraint. Sense is '<=', '>=' or '='. For '>=' the coefficients
// and the right-hand side are already negated, exactly as lp_lib.parse does, so
// the solver only ever sees "<=" rows and "=" rows.
struct LpConstraint {
  char sense = '<';
  double rhs = 0.0;
  std::vector<std::pair<int, double>> terms;  // column index -> coefficient
};

struct LpModel {
  std::vector<std::string> varnames;                    // column order
  std::unordered_map<std::string, int> index;           // name -> column
  std::vector<double> c;                                // objective coefficients
  std::vector<LpConstraint> constraints;                // all rows, in file order
  std::vector<double> lower;                            // per column
  std::vector<double> upper;                            // per column
  std::vector<int> ub_rows;                             // "<=" rows to hand to the LP
  std::vector<double> ub_rhs;
  std::vector<int> eq_rows;                             // "=" rows
  std::vector<double> eq_rhs;
  std::unordered_map<std::string, double> objective;     // name -> coefficient sum

  int column(const std::string& name) const {
    const auto it = index.find(name);
    return it == index.end() ? -1 : it->second;
  }
  double bound_lower(std::size_t col) const { return lower[col]; }
  double bound_upper(std::size_t col) const { return upper[col]; }
  bool has_binary_section() const { return has_binaries_; }

  bool has_binaries_ = false;
};

// Returns false and fills |error| when the file cannot be read or a mandatory
// section header is missing, mirroring the StopIteration that lp_lib.parse
// would raise from next(...).
bool parse_lp_file(const std::string& path, LpModel& out, std::string& error);

}  // namespace ocis_lp_seed

#endif  // OCIS_LP_SEED_LP_PARSE_H
