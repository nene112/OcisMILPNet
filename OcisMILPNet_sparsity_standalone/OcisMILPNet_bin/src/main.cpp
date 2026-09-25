#include "standalone_api.h"

#include <cstdlib>
#include <cstring>
#include <iostream>
#include <memory>
#include <string>

int main(int argc, char** argv) {
  std::unique_ptr<OcisStandalone, decltype(&ocis_destroy)> solver(
    ocis_create(), ocis_destroy);
  std::string case_dir;
  if (argc >= 2 && argv[1] && argv[1][0]) {
    case_dir = argv[1];
  }
  else if (const char* env = std::getenv("OCIS_CASE_DIR")) {
    case_dir = env;
  }
  else {
    case_dir = std::string(OCIS_PROJECT_ROOT) + "/data/dayudu";
  }
  case_dir = R"(E:\code test\web_node_graph\server/data/dayudu)";
  std::cout << "[standalone] case_dir=" << case_dir << std::endl;
  if (!ocis_load_sj(solver.get(), case_dir.c_str())) {
    const char* detail = ocis_last_error();
    if (detail && detail[0]) std::cerr << detail << std::endl;
    return 1;
  }
  if (!ocis_solve_sparsity(solver.get())) return 2;
  char* action = ocis_get_action_json(solver.get());
  const bool has_action = action != nullptr && std::strlen(action) > 2;
  ocis_free_string(action);
  if (!has_action || !ocis_write_output(solver.get())) return 3;
  std::cout << "Standalone sparsity calculation completed." << std::endl;
  return 0;
}
