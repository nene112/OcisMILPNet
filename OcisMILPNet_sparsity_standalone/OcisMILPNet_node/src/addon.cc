#define NAPI_VERSION 8
#include <node_api.h>

#include "standalone_api.h"

#include <cstring>
#include <exception>
#include <string>

namespace {

struct Handle
{
  OcisStandalone* instance = nullptr;
  bool busy = false;
};

struct SolveWork
{
  napi_env env = nullptr;
  napi_ref handle_ref = nullptr;
  napi_deferred deferred = nullptr;
  napi_async_work work = nullptr;
  Handle* handle = nullptr;
  int ok = 0;
  std::string error;
};

napi_value Undefined(napi_env env)
{
  napi_value value = nullptr;
  napi_get_undefined(env, &value);
  return value;
}

napi_value Throw(napi_env env, const char* message)
{
  napi_throw_error(env, nullptr, message);
  return nullptr;
}

Handle* Unwrap(napi_env env, napi_value value)
{
  void* data = nullptr;
  if (napi_get_value_external(env, value, &data) != napi_ok || data == nullptr)
  {
    return nullptr;
  }
  return static_cast<Handle*>(data);
}

void FinalizeHandle(napi_env, void* data, void*)
{
  auto* handle = static_cast<Handle*>(data);
  if (handle == nullptr) return;
  if (handle->instance != nullptr)
  {
    ocis_destroy(handle->instance);
    handle->instance = nullptr;
  }
  delete handle;
}

bool ReadUtf8(napi_env env, napi_value value, std::string* out)
{
  size_t length = 0;
  if (napi_get_value_string_utf8(env, value, nullptr, 0, &length) != napi_ok)
  {
    return false;
  }
  out->assign(length, '\0');
  if (length == 0) return true;
  return napi_get_value_string_utf8(env, value, out->data(), length + 1, &length)
      == napi_ok;
}

napi_value Create(napi_env env, napi_callback_info)
{
  auto* handle = new Handle();
  handle->instance = ocis_create();
  napi_value external = nullptr;
  napi_create_external(env, handle, FinalizeHandle, nullptr, &external);
  return external;
}

napi_value Destroy(napi_env env, napi_callback_info info)
{
  size_t argc = 1;
  napi_value argv[1];
  napi_get_cb_info(env, info, &argc, argv, nullptr, nullptr);
  if (argc < 1) return Throw(env, "destroy(handle) requires a solver handle");
  Handle* handle = Unwrap(env, argv[0]);
  if (handle == nullptr) return Throw(env, "invalid solver handle");
  if (handle->busy) return Throw(env, "solver is busy");
  if (handle->instance != nullptr)
  {
    ocis_destroy(handle->instance);
    handle->instance = nullptr;
  }
  return Undefined(env);
}

napi_value LoadCase(napi_env env, napi_callback_info info)
{
  size_t argc = 2;
  napi_value argv[2];
  napi_get_cb_info(env, info, &argc, argv, nullptr, nullptr);
  if (argc < 2) return Throw(env, "loadCase(handle, caseDir) requires 2 arguments");
  Handle* handle = Unwrap(env, argv[0]);
  if (handle == nullptr || handle->instance == nullptr)
  {
    return Throw(env, "invalid solver handle");
  }
  if (handle->busy) return Throw(env, "solver is busy");
  std::string case_dir;
  if (!ReadUtf8(env, argv[1], &case_dir) || case_dir.empty())
  {
    return Throw(env, "caseDir must be a non-empty string");
  }
  napi_value result = nullptr;
  int ok = 0;
  try
  {
    ok = ocis_load_case(handle->instance, case_dir.c_str()) != 0;
  }
  catch (const std::exception& ex)
  {
    return Throw(env, ex.what());
  }
  catch (...)
  {
    const char* detail = ocis_last_error();
    return Throw(env, (detail && detail[0]) ? detail : "loadCase failed");
  }
  napi_get_boolean(env, ok != 0, &result);
  return result;
}

napi_value LastError(napi_env env, napi_callback_info)
{
  const char* detail = ocis_last_error();
  napi_value result = nullptr;
  napi_create_string_utf8(env, detail ? detail : "", NAPI_AUTO_LENGTH, &result);
  return result;
}

napi_value JsonFromCString(napi_env env, char* text)
{
  napi_value result = nullptr;
  if (text == nullptr)
  {
    napi_get_null(env, &result);
    return result;
  }
  napi_create_string_utf8(env, text, NAPI_AUTO_LENGTH, &result);
  ocis_free_string(text);
  return result;
}

napi_value GetInfoJson(napi_env env, napi_callback_info info)
{
  size_t argc = 1;
  napi_value argv[1];
  napi_get_cb_info(env, info, &argc, argv, nullptr, nullptr);
  if (argc < 1) return Throw(env, "getInfoJson(handle) requires a solver handle");
  Handle* handle = Unwrap(env, argv[0]);
  if (handle == nullptr || handle->instance == nullptr)
  {
    return Throw(env, "invalid solver handle");
  }
  if (handle->busy) return Throw(env, "solver is busy");
  return JsonFromCString(env, ocis_get_info_json(handle->instance));
}

napi_value GetDemandJson(napi_env env, napi_callback_info info)
{
  size_t argc = 1;
  napi_value argv[1];
  napi_get_cb_info(env, info, &argc, argv, nullptr, nullptr);
  if (argc < 1) return Throw(env, "getDemandJson(handle) requires a solver handle");
  Handle* handle = Unwrap(env, argv[0]);
  if (handle == nullptr || handle->instance == nullptr)
  {
    return Throw(env, "invalid solver handle");
  }
  if (handle->busy) return Throw(env, "solver is busy");
  return JsonFromCString(env, ocis_get_demand_json(handle->instance));
}

napi_value GetStatusJson(napi_env env, napi_callback_info info)
{
  size_t argc = 1;
  napi_value argv[1];
  napi_get_cb_info(env, info, &argc, argv, nullptr, nullptr);
  if (argc < 1) return Throw(env, "getStatusJson(handle) requires a solver handle");
  Handle* handle = Unwrap(env, argv[0]);
  if (handle == nullptr || handle->instance == nullptr)
  {
    return Throw(env, "invalid solver handle");
  }
  return JsonFromCString(env, ocis_get_status_json(handle->instance));
}

napi_value SetLimits(napi_env env, napi_callback_info info)
{
  size_t argc = 2;
  napi_value argv[2];
  napi_get_cb_info(env, info, &argc, argv, nullptr, nullptr);
  if (argc < 1) return Throw(env, "setLimits(handle, json) requires a solver handle");
  Handle* handle = Unwrap(env, argv[0]);
  if (handle == nullptr || handle->instance == nullptr)
  {
    return Throw(env, "invalid solver handle");
  }
  if (handle->busy) return Throw(env, "solver is busy");
  std::string json = "{}";
  if (argc >= 2 && !ReadUtf8(env, argv[1], &json))
  {
    return Throw(env, "limits must be a JSON string");
  }
  napi_value result = nullptr;
  napi_get_boolean(env, ocis_set_limits(handle->instance, json.c_str()) != 0, &result);
  return result;
}

void ExecuteSolve(napi_env, void* data)
{
  auto* work = static_cast<SolveWork*>(data);
  try
  {
    work->ok = ocis_solve_sparsity(work->handle->instance);
  }
  catch (const std::exception& ex)
  {
    work->ok = 0;
    work->error = ex.what();
  }
  catch (...)
  {
    work->ok = 0;
    work->error = "ocis_solve_sparsity failed";
  }
}

void CompleteSolve(napi_env env, napi_status status, void* data)
{
  auto* work = static_cast<SolveWork*>(data);
  work->handle->busy = false;

  napi_value result = nullptr;
  if (status != napi_ok)
  {
    napi_create_string_utf8(env, "async solve cancelled", NAPI_AUTO_LENGTH, &result);
    napi_reject_deferred(env, work->deferred, result);
  }
  else if (!work->error.empty())
  {
    napi_create_string_utf8(env, work->error.c_str(), NAPI_AUTO_LENGTH, &result);
    napi_reject_deferred(env, work->deferred, result);
  }
  else
  {
    napi_get_boolean(env, work->ok != 0, &result);
    napi_resolve_deferred(env, work->deferred, result);
  }

  if (work->handle_ref != nullptr) napi_delete_reference(env, work->handle_ref);
  if (work->work != nullptr) napi_delete_async_work(env, work->work);
  delete work;
}

napi_value SolveSparsity(napi_env env, napi_callback_info info)
{
  size_t argc = 1;
  napi_value argv[1];
  napi_get_cb_info(env, info, &argc, argv, nullptr, nullptr);
  if (argc < 1) return Throw(env, "solveSparsity(handle) requires a solver handle");
  Handle* handle = Unwrap(env, argv[0]);
  if (handle == nullptr || handle->instance == nullptr)
  {
    return Throw(env, "invalid solver handle");
  }
  if (handle->busy) return Throw(env, "solver is busy");

  auto* work = new SolveWork();
  work->env = env;
  work->handle = handle;
  handle->busy = true;

  napi_value promise = nullptr;
  napi_create_promise(env, &work->deferred, &promise);
  napi_create_reference(env, argv[0], 1, &work->handle_ref);

  napi_value resource_name = nullptr;
  napi_create_string_utf8(env, "OcisMILPNet.solveSparsity", NAPI_AUTO_LENGTH, &resource_name);
  napi_create_async_work(env, nullptr, resource_name, ExecuteSolve, CompleteSolve, work, &work->work);
  napi_queue_async_work(env, work->work);
  return promise;
}

napi_value GetActionJson(napi_env env, napi_callback_info info)
{
  size_t argc = 1;
  napi_value argv[1];
  napi_get_cb_info(env, info, &argc, argv, nullptr, nullptr);
  if (argc < 1) return Throw(env, "getActionJson(handle) requires a solver handle");
  Handle* handle = Unwrap(env, argv[0]);
  if (handle == nullptr || handle->instance == nullptr)
  {
    return Throw(env, "invalid solver handle");
  }
  if (handle->busy) return Throw(env, "solver is busy");

  char* text = ocis_get_action_json(handle->instance);
  return JsonFromCString(env, text);
}

napi_value WriteOutput(napi_env env, napi_callback_info info)
{
  size_t argc = 1;
  napi_value argv[1];
  napi_get_cb_info(env, info, &argc, argv, nullptr, nullptr);
  if (argc < 1) return Throw(env, "writeOutput(handle) requires a solver handle");
  Handle* handle = Unwrap(env, argv[0]);
  if (handle == nullptr || handle->instance == nullptr)
  {
    return Throw(env, "invalid solver handle");
  }
  if (handle->busy) return Throw(env, "solver is busy");
  napi_value result = nullptr;
  napi_get_boolean(env, ocis_write_output(handle->instance) != 0, &result);
  return result;
}

napi_value Init(napi_env env, napi_value exports)
{
  struct Item
  {
    const char* name;
    napi_callback cb;
  };
  const Item items[] = {
    {"create", Create},
    {"destroy", Destroy},
    {"loadCase", LoadCase},
    {"loadSj", LoadCase},
    {"lastError", LastError},
    {"getInfoJson", GetInfoJson},
    {"getDemandJson", GetDemandJson},
    {"getStatusJson", GetStatusJson},
    {"setLimits", SetLimits},
    {"solveSparsity", SolveSparsity},
    {"getActionJson", GetActionJson},
    {"writeOutput", WriteOutput},
  };
  for (const Item& item : items)
  {
    napi_value fn = nullptr;
    napi_create_function(env, item.name, NAPI_AUTO_LENGTH, item.cb, nullptr, &fn);
    napi_set_named_property(env, exports, item.name, fn);
  }
  return exports;
}

}  // namespace

NAPI_MODULE(OcisMILPNet, Init)
