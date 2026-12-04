cmake_minimum_required(VERSION 3.20)
project(OcisLpSeed LANGUAGES CXX)

add_library(OcisLpSeed STATIC
  lp_parse.cpp
  lp_solve.cpp
)
add_library(OCIS::LpSeed ALIAS OcisLpSeed)
target_include_directories(OcisLpSeed PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_compile_features(OcisLpSeed PUBLIC cxx_std_20)

if(OCIS_HAVE_HIGHS)
  target_compile_definitions(OcisLpSeed PRIVATE OCIS_HAVE_HIGHS=1)
  # HiGHS headers include each other relative to <highs/>, so both roots are needed.
  target_include_directories(OcisLpSeed PRIVATE
    "${OCIS_HIGHS_INCLUDE_DIR}"
    "${OCIS_HIGHS_INCLUDE_DIR}/highs")
  target_link_libraries(OcisLpSeed PUBLIC "${OCIS_HIGHS_LIBRARY}")
else()
  message(WARNING
    "HiGHS was not found; modules/lp_seed builds without a solver "
    "(set -DOCIS_HIGHS_ROOT=<dir with include/highs and lib/highs.lib>)")
endif()

add_executable(ocis_lp_seed_tool cli/lp_seed_tool.cpp)
target_link_libraries(ocis_lp_seed_tool PRIVATE OCIS::LpSeed)

if(OCIS_HAVE_HIGHS AND EXISTS "${OCIS_HIGHS_RUNTIME_DIR}/highs.dll")
  add_custom_command(TARGET ocis_lp_seed_tool POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
      "${OCIS_HIGHS_RUNTIME_DIR}/highs.dll"
      "$<TARGET_FILE_DIR:ocis_lp_seed_tool>")
endif()
