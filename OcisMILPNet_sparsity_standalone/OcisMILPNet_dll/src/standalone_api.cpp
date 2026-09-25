#include "standalone_api.h"

#include "FileInteraction.h"
#include "ocis_scip_utils.h"
#include "ocis_solve_progress.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <set>
#include <string>
#include <vector>

struct OcisStandalone {
  OCIS_scip solver;
  std::filesystem::path case_dir;
  std::string model;
  std::string edges_rel;
  std::string input_rel;
  std::string demand_rel;
  std::string demand_source;
  std::string config_demand_rel;
  bool loaded = false;
  OcisSolveProgress progress;
};

namespace {
std::string g_last_error;

std::string slash_path(const std::filesystem::path& path) {
  std::string value = std::filesystem::absolute(path).generic_string();
  if (value.empty() || value.back() != '/') value.push_back('/');
  return value;
}

void set_error(const std::string& message) {
  g_last_error = message;
  std::cerr << message << std::endl;
}

std::filesystem::path first_file(
    const std::filesystem::path& root,
    const std::vector<std::string>& rels) {
  for (const auto& rel : rels) {
    const auto candidate = root / rel;
    if (std::filesystem::exists(candidate) &&
        std::filesystem::is_regular_file(candidate)) {
      return candidate;
    }
  }
  return {};
}

std::string rel_posix(
    const std::filesystem::path& root, const std::filesystem::path& file) {
  return std::filesystem::relative(file, root).generic_string();
}

bool apply_sj_unit_mapping(OCIS_scip::MILP_param& params, const std::string& root) {
  const std::string need_q = root + "input/sj-unit_need_Q.csv";
  const std::string config_dat = root + "config.dat";
  const std::string unit_csv = root + "unit.csv";
  if (!std::filesystem::exists(need_q) || !std::filesystem::exists(config_dat) ||
      !std::filesystem::exists(unit_csv)) {
    return false;
  }

  params.boundary_flow_string = need_q;
  params.boundary_flow = read_csv_tm(params.boundary_flow_string);
  ConvertBoundaryFlowTime(
      params.boundary_flow, params.time_start_t, params.T, 86400);
  WaterUnitMapper unit_mapper;
  if (!unit_mapper.Init(config_dat, unit_csv)) {
    set_error("Failed to load SJ water-unit mapping files under " + root);
    return false;
  }
  process_T mapped_boundary_flow;
  int mapped_count = 0;
  for (const auto& [code, process] : params.boundary_flow) {
    const std::string target_name = unit_mapper.GetTarget(code);
    if (target_name.empty()) continue;
    mapped_boundary_flow[target_name] = process;
    ++mapped_count;
  }
  params.boundary_flow = std::move(mapped_boundary_flow);
  std::cout << "[SJ unit mapping] mapped allocation units=" << mapped_count
            << std::endl;
  return true;
}

std::string strip_json_line_comments(const std::string& text) {
  std::string out;
  out.reserve(text.size());
  bool in_str = false;
  bool esc = false;
  for (std::size_t i = 0; i < text.size(); ++i) {
    const char c = text[i];
    if (in_str) {
      out.push_back(c);
      if (esc) {
        esc = false;
      } else if (c == '\\') {
        esc = true;
      } else if (c == '"') {
        in_str = false;
      }
      continue;
    }
    if (c == '"') {
      in_str = true;
      out.push_back(c);
      continue;
    }
    if (c == '/' && i + 1 < text.size() && text[i + 1] == '/') {
      while (i < text.size() && text[i] != '\n') ++i;
      if (i < text.size()) out.push_back('\n');
      continue;
    }
    out.push_back(c);
  }
  return out;
}

std::string posix_rel_safe(std::string rel) {
  for (char& ch : rel) {
    if (ch == '\\') ch = '/';
  }
  while (!rel.empty() && rel.front() == '/') rel.erase(rel.begin());
  return rel;
}

bool is_safe_rel(const std::string& rel) {
  return !rel.empty() && rel.find("..") == std::string::npos;
}

struct OcisDataConfigPaths {
  std::string model;
  std::filesystem::path edges;
  std::filesystem::path input_json;
  std::filesystem::path boundary_flow;
};

bool read_ocis_data_config(
    const std::filesystem::path& case_dir, OcisDataConfigPaths& out) {
  const auto cfg = case_dir / "OCIS_dataConfig.json";
  if (!std::filesystem::exists(cfg) || !std::filesystem::is_regular_file(cfg)) {
    return false;
  }
  std::ifstream in(cfg);
  if (!in) return false;
  const std::string text(
      (std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
  nlohmann::json root;
  try {
    root = nlohmann::json::parse(strip_json_line_comments(text));
  } catch (...) {
    return false;
  }
  std::string model = root.value("selected_model", std::string("HDCM"));
  if (model.empty()) model = "HDCM";
  nlohmann::json block;
  if (root.contains(model) && root[model].is_object()) {
    block = root[model];
  } else if (root.contains("HDCM") && root["HDCM"].is_object()) {
    model = "HDCM";
    block = root["HDCM"];
  } else {
    return false;
  }
  out.model = model;
  auto take = [&](const char* key) -> std::filesystem::path {
    if (!block.contains(key) || !block[key].is_string()) return {};
    const auto rel = posix_rel_safe(block[key].get<std::string>());
    if (!is_safe_rel(rel)) return {};
    const auto candidate = case_dir / rel;
    if (std::filesystem::exists(candidate) &&
        std::filesystem::is_regular_file(candidate)) {
      return candidate;
    }
    return {};
  };
  out.edges = take("edges_path");
  out.input_json = take("input_json_path");
  out.boundary_flow = take("boundary_flow_path");
  return true;
}

void merge_optional_fixed_inflows(
    OCIS_scip::MILP_param& params, const std::string& root) {
  const std::string obs_path = root + "input/action_obs100.csv";
  if (!std::filesystem::exists(obs_path)) return;
  const process_T source_flow = read_csv_tm(obs_path);
  const std::vector<std::string> fixed_inflows = {"黄壁庄", "引江口"};
  for (const std::string& source_name : fixed_inflows) {
    const auto source_it = source_flow.find(source_name);
    if (source_it == source_flow.end() || source_it->second.empty()) continue;
    params.boundary_flow[source_name] = source_it->second;
    std::cout << "[fixed inflow] " << source_name
              << " periods=" << source_it->second.size() << std::endl;
  }
}

char* dup_text(const std::string& text) {
  char* result = new char[text.size() + 1];
  std::memcpy(result, text.c_str(), text.size() + 1);
  return result;
}

nlohmann::json process_to_plan(
    const process_T& flow, const std::string& file, const std::string& source) {
  std::set<time_t> stamps;
  std::vector<std::string> columns;
  for (const auto& kv : flow) {
    columns.push_back(kv.first);
    for (const auto& pt : kv.second) stamps.insert(pt.first);
  }
  nlohmann::json out;
  out["file"] = file;
  out["source"] = source;
  out["format"] = "process";
  out["objectCount"] = columns.size();
  out["stampCount"] = stamps.size();
  const std::size_t cells = columns.size() * stamps.size();
  if (stamps.empty() || cells > 80000) {
    out["embedded"] = false;
    return out;
  }
  out["embedded"] = true;
  out["timeKind"] = "datetime";
  std::vector<time_t> ordered(stamps.begin(), stamps.end());
  const time_t t0 = ordered.front();
  out["t0"] = FormatTime(t0);
  nlohmann::json times = nlohmann::json::array();
  nlohmann::json labels = nlohmann::json::array();
  for (time_t t : ordered) {
    times.push_back(static_cast<double>(t - t0));
    labels.push_back(FormatTime(t));
  }
  out["times"] = times;
  out["timeLabels"] = labels;
  out["columns"] = columns;
  nlohmann::json series = nlohmann::json::object();
  for (const auto& name : columns) {
    nlohmann::json arr = nlohmann::json::array();
    const auto found = flow.find(name);
    for (time_t t : ordered) {
      if (found == flow.end()) {
        arr.push_back(nullptr);
        continue;
      }
      const auto it = found->second.find(t);
      if (it == found->second.end()) arr.push_back(nullptr);
      else arr.push_back(it->second);
    }
    series[name] = arr;
  }
  out["series"] = series;
  out["rowCount"] = ordered.size();
  return out;
}
}

const char* ocis_last_error() { return g_last_error.c_str(); }

OcisStandalone* ocis_create() { return new OcisStandalone(); }

void ocis_destroy(OcisStandalone* instance) { delete instance; }

int ocis_load_case(OcisStandalone* instance, const char* case_dir) {
  g_last_error.clear();
  if (instance == nullptr || case_dir == nullptr) {
    set_error("invalid solver handle or case directory");
    return 0;
  }
  instance->loaded = false;
  instance->progress.phase.store(0);
  instance->progress.busy.store(0);
  instance->model.clear();
  instance->edges_rel.clear();
  instance->input_rel.clear();
  instance->demand_rel.clear();
  instance->demand_source.clear();
  instance->config_demand_rel.clear();
  instance->case_dir = std::filesystem::absolute(case_dir);
  const std::string root = slash_path(instance->case_dir);

  OcisDataConfigPaths cfg;
  const bool have_cfg = read_ocis_data_config(instance->case_dir, cfg);
  if (have_cfg) instance->model = cfg.model;
  if (have_cfg && !cfg.boundary_flow.empty()) {
    instance->config_demand_rel = rel_posix(instance->case_dir, cfg.boundary_flow);
  }
  auto edges_file = have_cfg ? cfg.edges : std::filesystem::path{};
  auto input_file = have_cfg ? cfg.input_json : std::filesystem::path{};
  if (edges_file.empty()) {
    edges_file = first_file(instance->case_dir, {
        "mesh/edges_new.csv", "mesh/edges.csv", "mesh/edges_utf8.csv",
        "edges.csv", "edges_new.csv"});
  }
  if (input_file.empty()) {
    input_file = first_file(instance->case_dir, {
        "input/input.json", "input.json"});
  }
  if (edges_file.empty() || input_file.empty()) {
    set_error("案例目录与主项目不一致或缺少边文件/input.json: " + root);
    return 0;
  }

  auto& solver = instance->solver;
  solver.dirpath = root;
  instance->edges_rel = rel_posix(instance->case_dir, edges_file);
  instance->input_rel = rel_posix(instance->case_dir, input_file);
  solver.mesh_path =
      (instance->edges_rel.find("mesh/") == 0) ? "mesh/" : "";
  try {
    solver.input_params = solver.MILP_read_input(
        root, instance->edges_rel, instance->input_rel);
  } catch (const std::exception& ex) {
    set_error(std::string("读取案例失败: ") + ex.what());
    return 0;
  }

  auto& params = solver.input_params;
  const bool used_sj_map = apply_sj_unit_mapping(params, root);
  if (!used_sj_map && g_last_error.size()) return 0;
  if (used_sj_map) {
    instance->demand_rel = "input/sj-unit_need_Q.csv";
    instance->demand_source = "sj_map";
  } else if (!params.boundary_flow.empty()) {
    instance->demand_rel = instance->input_rel;
    instance->demand_source = "json_waterDemand";
    std::cout << "[load] using waterDemand from " << instance->input_rel
              << " under " << root << std::endl;
  } else if (!cfg.boundary_flow.empty()) {
    params.boundary_flow_string = cfg.boundary_flow.generic_string();
    params.boundary_flow = read_csv_tm(params.boundary_flow_string);
    instance->demand_rel = rel_posix(instance->case_dir, cfg.boundary_flow);
    instance->demand_source = "config_boundary_flow";
    std::cout << "[load] " << cfg.model << ".boundary_flow_path="
              << instance->demand_rel << std::endl;
  } else {
    const auto demand_csv = first_file(instance->case_dir, {
        "input/waterdemand.csv", "input/waterdemand_td.csv",
        "input/waterdemand_td_obs.csv"});
    if (!demand_csv.empty()) {
      params.boundary_flow_string = demand_csv.generic_string();
      params.boundary_flow = read_csv_tm(params.boundary_flow_string);
      instance->demand_rel = rel_posix(instance->case_dir, demand_csv);
      instance->demand_source = "csv_fallback";
    }
  }

  if (params.boundary_flow.empty()) {
    set_error("案例没有需水过程（input.json 的 waterDemand 为空，且无 HDCM.boundary_flow_path / waterdemand.csv）: " + root);
    return 0;
  }

  solver.set_demand_from_boundary_flow(params);
  merge_optional_fixed_inflows(params, root);

  process_T water_demand;
  solver.set_W(water_demand, params);
  params.input_path = root + "input/";
  params.outputpath = root + "output/";
  std::filesystem::create_directories(params.outputpath);
  instance->loaded = true;
  instance->progress.phase.store(1);
  return 1;
}

int ocis_load_sj(OcisStandalone* instance, const char* case_dir) {
  return ocis_load_case(instance, case_dir);
}

char* ocis_get_info_json(OcisStandalone* instance) {
  nlohmann::json info;
  info["ok"] = instance != nullptr && instance->loaded;
  if (instance == nullptr) {
    info["error"] = "invalid solver handle";
    return dup_text(info.dump());
  }
  info["caseDir"] = instance->case_dir.generic_string();
  info["model"] = instance->model;
  info["edges"] = instance->edges_rel;
  info["inputJson"] = instance->input_rel;
  info["demandFile"] = instance->demand_rel;
  info["demandSource"] = instance->demand_source;
  info["configDemandFile"] = instance->config_demand_rel;
  if (instance->loaded) {
    const auto& params = instance->solver.input_params;
    info["objectCount"] = params.boundary_flow.size();
    info["T"] = params.T;
    info["dt"] = params.dt;
    info["startTime"] = params.time_start;
  }
  return dup_text(info.dump());
}

char* ocis_get_demand_json(OcisStandalone* instance) {
  if (instance == nullptr || !instance->loaded) {
    nlohmann::json err;
    err["ok"] = false;
    err["error"] = "case not loaded";
    return dup_text(err.dump());
  }
  nlohmann::json plan = process_to_plan(
      instance->solver.input_params.boundary_flow,
      instance->demand_rel, instance->demand_source);
  plan["ok"] = true;
  plan["rel"] = instance->demand_rel;
  return dup_text(plan.dump());
}

namespace {
const char* scip_status_name(int code) {
  switch (static_cast<SCIP_STATUS>(code)) {
    case SCIP_STATUS_UNKNOWN: return "UNKNOWN";
    case SCIP_STATUS_USERINTERRUPT: return "USERINTERRUPT";
    case SCIP_STATUS_NODELIMIT: return "NODELIMIT";
    case SCIP_STATUS_TOTALNODELIMIT: return "TOTALNODELIMIT";
    case SCIP_STATUS_STALLNODELIMIT: return "STALLNODELIMIT";
    case SCIP_STATUS_TIMELIMIT: return "TIMELIMIT";
    case SCIP_STATUS_MEMLIMIT: return "MEMLIMIT";
    case SCIP_STATUS_GAPLIMIT: return "GAPLIMIT";
    case SCIP_STATUS_SOLLIMIT: return "SOLLIMIT";
    case SCIP_STATUS_BESTSOLLIMIT: return "BESTSOLLIMIT";
    case SCIP_STATUS_RESTARTLIMIT: return "RESTARTLIMIT";
    case SCIP_STATUS_OPTIMAL: return "OPTIMAL";
    case SCIP_STATUS_INFEASIBLE: return "INFEASIBLE";
    case SCIP_STATUS_UNBOUNDED: return "UNBOUNDED";
    case SCIP_STATUS_INFORUNBD: return "INFORUNBD";
    default: return "OTHER";
  }
}

double json_positive_number(const nlohmann::json& j, const char* key) {
  if (!j.contains(key) || j[key].is_null()) return -1;
  if (!j[key].is_number()) return -1;
  const double value = j[key].get<double>();
  if (!std::isfinite(value) || value <= 0) return -1;
  return value;
}

void refresh_wall(OcisSolveProgress& progress) {
  if (progress.busy.load(std::memory_order_relaxed) == 0) return;
  const long long start = progress.wall_start_ms.load(std::memory_order_relaxed);
  if (start <= 0) return;
  const auto now = std::chrono::duration_cast<std::chrono::milliseconds>(
      std::chrono::steady_clock::now().time_since_epoch()).count();
  progress.wall_sec.store(
      static_cast<double>(now - start) / 1000.0, std::memory_order_relaxed);
}
}

char* ocis_get_status_json(OcisStandalone* instance) {
  nlohmann::json status;
  if (instance == nullptr) {
    status["ok"] = false;
    status["error"] = "invalid solver handle";
    return dup_text(status.dump());
  }
  auto& progress = instance->progress;
  refresh_wall(progress);
  const int phase = progress.phase.load(std::memory_order_relaxed);
  const int scip_code = progress.scip_status.load(std::memory_order_relaxed);
  status["ok"] = true;
  status["busy"] = progress.busy.load(std::memory_order_relaxed) != 0;
  status["loaded"] = instance->loaded;
  status["phase"] = ocis_progress_phase_name(phase);
  status["phaseCode"] = phase;
  status["scipStatus"] = scip_status_name(scip_code);
  status["scipStatusCode"] = scip_code;
  status["nodes"] = progress.nodes.load(std::memory_order_relaxed);
  status["nodesLimit"] = progress.nodes_limit.load(std::memory_order_relaxed);
  status["lpIterations"] = progress.lp_iterations.load(std::memory_order_relaxed);
  status["lpIterationLimit"] =
      progress.lp_iteration_limit.load(std::memory_order_relaxed);
  status["timeSec"] = progress.time_sec.load(std::memory_order_relaxed);
  status["timeLimit"] = progress.time_limit.load(std::memory_order_relaxed);
  status["wallSec"] = progress.wall_sec.load(std::memory_order_relaxed);
  status["solveCall"] = progress.solve_call.load(std::memory_order_relaxed);
  status["solveCallLimit"] =
      progress.solve_call_limit.load(std::memory_order_relaxed);
  status["nsols"] = progress.nsols.load(std::memory_order_relaxed);
  status["primalBound"] = progress.primal_bound.load(std::memory_order_relaxed);
  return dup_text(status.dump());
}

int ocis_set_limits(OcisStandalone* instance, const char* json_text) {
  g_last_error.clear();
  if (instance == nullptr) {
    set_error("invalid solver handle");
    return 0;
  }
  nlohmann::json root = nlohmann::json::object();
  if (json_text != nullptr && json_text[0] != '\0') {
    try {
      root = nlohmann::json::parse(json_text);
    } catch (const std::exception& ex) {
      set_error(std::string("setLimits JSON 无效: ") + ex.what());
      return 0;
    }
  }
  if (!root.is_object()) {
    set_error("setLimits 需要 JSON 对象");
    return 0;
  }
  auto& progress = instance->progress;
  const double time_limit = json_positive_number(root, "time");
  const double nodes = json_positive_number(root, "nodes");
  const double lp_iterations = json_positive_number(root, "lpIterations");
  const double solve_calls = json_positive_number(root, "solveCalls");
  progress.time_limit.store(time_limit, std::memory_order_relaxed);
  progress.nodes_limit.store(
      nodes > 0 ? static_cast<long long>(nodes) : -1, std::memory_order_relaxed);
  progress.lp_iteration_limit.store(
      lp_iterations > 0 ? static_cast<long long>(lp_iterations) : -1,
      std::memory_order_relaxed);
  if (solve_calls > 0) {
    progress.solve_call_limit.store(
        static_cast<int>(solve_calls), std::memory_order_relaxed);
    progress.solve_call_limit_locked.store(1, std::memory_order_relaxed);
  } else {
    progress.solve_call_limit.store(0, std::memory_order_relaxed);
    progress.solve_call_limit_locked.store(0, std::memory_order_relaxed);
  }
  return 1;
}

int ocis_solve_sparsity(OcisStandalone* instance) {
  if (instance == nullptr || !instance->loaded) return 0;
  auto& progress = instance->progress;
  progress.busy.store(1);
  progress.phase.store(2);
  progress.solve_call.store(0);
  progress.nodes.store(0);
  progress.lp_iterations.store(0);
  progress.time_sec.store(0);
  progress.wall_sec.store(0);
  progress.scip_status.store(0);
  progress.nsols.store(0);
  const auto start_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
      std::chrono::steady_clock::now().time_since_epoch()).count();
  progress.wall_start_ms.store(start_ms);
  ocis_progress_bind(&progress);
  int ok = 0;
  try {
    auto& solver = instance->solver;
    solver.result = solver.MILP_ocis_solver_LP_PathwaysPlanning_sparsity(
        solver.input_params);
    ok = solver.result.solution.count("Q") != 0 ? 1 : 0;
  } catch (...) {
    ok = 0;
  }
  refresh_wall(progress);
  progress.busy.store(0);
  progress.phase.store(ok ? 3 : 4);
  ocis_progress_unbind();
  return ok;
}

char* ocis_get_action_json(OcisStandalone* instance) {
  if (instance == nullptr) return nullptr;
  nlohmann::json action;
  const auto found = instance->solver.result.solution.find("Q");
  if (found != instance->solver.result.solution.end()) {
    for (const auto& [name, values] : found->second) {
      for (std::size_t index = 0; index < values.size(); ++index) {
        const time_t timestamp = instance->solver.input_params.time_start_t +
            static_cast<time_t>(index * instance->solver.input_params.dt);
        action[name][FormatTime(timestamp)] = values[index];
      }
    }
  }
  const std::string text = action.dump();
  return dup_text(text);
}

void ocis_free_string(char* value) { delete[] value; }

int ocis_write_output(OcisStandalone* instance) {
  if (instance == nullptr) return 0;
  auto& solver = instance->solver;
  solver.Summary_dyunamic_border(solver.input_params, solver.result.solution);
  solver.result.solution["action"] = solver.result.solution["Q"];
  solver.MILP_write_output(
      solver.input_params, solver.result, slash_path(instance->case_dir),
      "action_td.csv");
  solver.balance_check(solver.input_params);
  return 1;
}
