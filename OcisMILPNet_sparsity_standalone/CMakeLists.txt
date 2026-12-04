cmake_minimum_required(VERSION 3.20)
project(OcisMILPNetSparsityStandalone LANGUAGES CXX)

enable_testing()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

set(SCIP_ROOT "${CMAKE_SOURCE_DIR}/third_party/scip" CACHE PATH
    "SCIP Optimization Suite installation root")
find_path(SCIP_INCLUDE_DIR
    NAMES scip/scip.h
    HINTS "${SCIP_ROOT}/include"
)
find_library(SCIP_LIBRARY
    NAMES libscip scip
    HINTS "${SCIP_ROOT}/lib"
)
set(SCIP_RUNTIME_DIR "${SCIP_ROOT}/bin" CACHE PATH
    "Directory containing SCIP runtime DLLs")

if(NOT SCIP_INCLUDE_DIR OR NOT SCIP_LIBRARY)
    message(FATAL_ERROR
        "SCIP was not found. Set -DSCIP_ROOT=<SCIP Optimization Suite root>; "
        "the directory must contain include/scip/scip.h and lib/libscip.lib.")
endif()

# Time-window packing (pure C99, no SCIP dependency). Provides the
# OCIS::WindowPacking static library and, with
# -DOCIS_WINDOW_PACKING_BUILD_TESTS=ON, its test. Nothing links it yet.
option(OCIS_BUILD_WINDOW_PACKING "Build the window packing module" ON)
if(OCIS_BUILD_WINDOW_PACKING)
  add_subdirectory(modules/window_packing)
endif()

# LP-guided seed pipeline (tools/lp_seed ported to C++). Needs HiGHS for the LP
# relaxation and the time-indexed MILP; without it the module still compiles but
# refuses to solve.
set(OCIS_HIGHS_ROOT "${CMAKE_SOURCE_DIR}/third_party/highs" CACHE PATH
    "HiGHS installation root (include/highs, lib/highs.lib)")
find_path(OCIS_HIGHS_INCLUDE_DIR
    NAMES highs/interfaces/highs_c_api.h
    HINTS "${OCIS_HIGHS_ROOT}/include")
find_library(OCIS_HIGHS_LIBRARY
    NAMES highs
    HINTS "${OCIS_HIGHS_ROOT}/lib")
set(OCIS_HIGHS_RUNTIME_DIR "${OCIS_HIGHS_ROOT}/bin" CACHE PATH
    "Directory containing highs.dll")
if(OCIS_HIGHS_INCLUDE_DIR AND OCIS_HIGHS_LIBRARY)
  set(OCIS_HAVE_HIGHS ON)
else()
  set(OCIS_HAVE_HIGHS OFF)
endif()
option(OCIS_BUILD_LP_SEED "Build the C++ lp_seed module" ON)
if(OCIS_BUILD_LP_SEED)
  add_subdirectory(modules/lp_seed)
endif()

add_subdirectory(OcisMILPNet_dll)
add_subdirectory(OcisMILPNet_bin)
add_subdirectory(OcisMILPNet_dlltest)

option(OCIS_BUILD_NODE_ADDON "Build Node.js native addon (.node)" ON)
if(OCIS_BUILD_NODE_ADDON)
  find_program(NODE_EXECUTABLE NAMES node node.exe)
  if(NODE_EXECUTABLE)
    add_subdirectory(OcisMILPNet_node)
  else()
    message(WARNING
      "OCIS_BUILD_NODE_ADDON is ON but node was not found; skipping OcisMILPNet_node")
  endif()
endif()
