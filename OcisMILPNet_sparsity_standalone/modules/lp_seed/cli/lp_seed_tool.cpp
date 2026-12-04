// Command line front end for the ported lp_seed pipeline.
//
// Commands are added step by step; "parse-dump" and "solve-lp" exist so the
// ported parser and HiGHS wiring can be diffed against the Python reference.

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "lp_parse.h"
#include "lp_solve.h"

namespace {

int usage() {
  std::fprintf(stderr,
               "usage: ocis_lp_seed_tool <command> [args]\n"
               "  parse-dump <master.lp>            parser signature\n"
               "  solve-lp   <master.lp>            LP relaxation only\n");
  return 64;
}

std::size_t count_prefix(const ocis_lp_seed::LpModel& m, const char* prefix) {
  const std::size_t n = std::strlen(prefix);
  std::size_t c = 0;
  for (const std::string& v : m.varnames) {
    if (v.size() >= n && v.compare(0, n, prefix) == 0) ++c;
  }
  return c;
}

int cmd_parse_dump(const std::string& path) {
  ocis_lp_seed::LpModel m;
  std::string err;
  if (!ocis_lp_seed::parse_lp_file(path, m, err)) {
    std::fprintf(stderr, "parse failed: %s\n", err.c_str());
    return 1;
  }
  std::size_t terms = 0, uniq = 0;
  for (const auto& c : m.constraints) {
    std::vector<int> cols;
    cols.reserve(c.terms.size());
    for (const auto& t : c.terms) cols.push_back(t.first);
    std::sort(cols.begin(), cols.end());
    cols.erase(std::unique(cols.begin(), cols.end()), cols.end());
    terms += c.terms.size();
    uniq += cols.size();
  }
  double obj_sum = 0.0;
  for (const auto& kv : m.objective) obj_sum += kv.second;

  std::printf("nvars %zu\n", m.varnames.size());
  std::printf("nrows %zu nnz %zu (raw %zu)\n", m.constraints.size(), uniq, terms);
  std::printf("n_ub %zu n_eq %zu\n", m.ub_rows.size(), m.eq_rows.size());
  std::printf("obj_terms %zu\n", m.objective.size());
  std::printf("alpha %zu\n", count_prefix(m, "lbbd_alpha_"));
  std::printf("x_ %zu\n", count_prefix(m, "lbbd_x_"));
  std::printf("q_ %zu\n", count_prefix(m, "lbbd_master_q_"));
  std::printf("obj_sum %.6f\n", obj_sum);
  std::printf("has_binaries %d\n", m.has_binaries_ ? 1 : 0);
  for (std::size_t i = 0; i < m.varnames.size() && i < 3; ++i) {
    std::printf("var[%zu] %s [%g, %g]\n", i, m.varnames[i].c_str(),
                m.lower[i], m.upper[i]);
  }
  return 0;
}

int cmd_solve_lp(const std::string& path) {
  ocis_lp_seed::LpModel m;
  std::string err;
  if (!ocis_lp_seed::parse_lp_file(path, m, err)) {
    std::fprintf(stderr, "parse failed: %s\n", err.c_str());
    return 1;
  }
  ocis_lp_seed::LpSolveOptions opt;
  ocis_lp_seed::LpSolution sol;
  if (!ocis_lp_seed::solve_lp(m, opt, sol, err)) {
    std::fprintf(stderr, "solve failed: %s\n", err.c_str());
    return 1;
  }
  std::printf("status %d objective %.6f model_status %d\n",
              static_cast<int>(sol.status), sol.objective, sol.highs_model_status);
  return 0;
}

}  // namespace

int main(int argc, char** argv) {
  if (argc < 3) return usage();
  const std::string cmd = argv[1];
  const std::string path = argv[2];
  if (cmd == "parse-dump") return cmd_parse_dump(path);
  if (cmd == "solve-lp") return cmd_solve_lp(path);
  return usage();
}
