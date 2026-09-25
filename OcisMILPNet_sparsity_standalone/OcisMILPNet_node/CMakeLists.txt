if(NOT NODE_EXECUTABLE)
  find_program(NODE_EXECUTABLE NAMES node node.exe REQUIRED)
endif()

execute_process(
  COMMAND "${NODE_EXECUTABLE}" -p "process.version.slice(1)"
  OUTPUT_VARIABLE NODE_VERSION
  OUTPUT_STRIP_TRAILING_WHITESPACE
  RESULT_VARIABLE NODE_VERSION_RESULT
)
if(NOT NODE_VERSION_RESULT EQUAL 0 OR NODE_VERSION STREQUAL "")
  message(FATAL_ERROR "Could not query the Node.js version from ${NODE_EXECUTABLE}")
endif()

if(WIN32)
  file(TO_CMAKE_PATH "$ENV{LOCALAPPDATA}/node-gyp/Cache/${NODE_VERSION}" _node_gyp_default)
else()
  file(TO_CMAKE_PATH "$ENV{HOME}/.cache/node-gyp/${NODE_VERSION}" _node_gyp_default)
endif()
set(NODE_GYP_DIR "${_node_gyp_default}" CACHE PATH
    "node-gyp header/lib cache for the current Node version")

set(NODE_INCLUDE_DIR "${NODE_GYP_DIR}/include/node")
if(WIN32)
  set(NODE_LIB "${NODE_GYP_DIR}/x64/node.lib")
endif()

if(NOT EXISTS "${NODE_INCLUDE_DIR}/node_api.h" OR (WIN32 AND NOT EXISTS "${NODE_LIB}"))
  message(STATUS "Installing Node ${NODE_VERSION} headers via node-gyp")
  execute_process(
    COMMAND npx --yes node-gyp install ${NODE_VERSION}
    RESULT_VARIABLE NODE_GYP_INSTALL_RESULT
  )
  if(NOT NODE_GYP_INSTALL_RESULT EQUAL 0)
    message(FATAL_ERROR "npx node-gyp install ${NODE_VERSION} failed")
  endif()
endif()

if(NOT EXISTS "${NODE_INCLUDE_DIR}/node_api.h")
  message(FATAL_ERROR
    "node_api.h was not found under ${NODE_INCLUDE_DIR}. "
    "Run: npx node-gyp install ${NODE_VERSION}")
endif()
if(WIN32 AND NOT EXISTS "${NODE_LIB}")
  message(FATAL_ERROR "node.lib was not found at ${NODE_LIB}")
endif()

add_library(OcisMILPNetNode MODULE
  src/addon.cc
  src/win_delay_load_hook.cc
)
set_target_properties(OcisMILPNetNode PROPERTIES
  OUTPUT_NAME OcisMILPNet
  PREFIX ""
  SUFFIX ".node"
)
target_compile_features(OcisMILPNetNode PRIVATE cxx_std_20)
target_compile_definitions(OcisMILPNetNode PRIVATE
  NAPI_VERSION=8
  BUILDING_NODE_EXTENSION
  HOST_BINARY="node.exe"
)
target_compile_options(OcisMILPNetNode PRIVATE /utf-8)
target_include_directories(OcisMILPNetNode PRIVATE
  ${NODE_INCLUDE_DIR}
)
target_link_libraries(OcisMILPNetNode PRIVATE
  OcisMILPNetDll
  "${NODE_LIB}"
  delayimp.lib
)
target_link_options(OcisMILPNetNode PRIVATE
  /DELAYLOAD:node.exe
)

add_custom_command(TARGET OcisMILPNetNode POST_BUILD
  COMMAND ${CMAKE_COMMAND} -E copy_if_different
          $<TARGET_FILE:OcisMILPNetDll>
          $<TARGET_FILE_DIR:OcisMILPNetNode>
)
if(IS_DIRECTORY "${SCIP_RUNTIME_DIR}")
  add_custom_command(TARGET OcisMILPNetNode POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_directory
            ${SCIP_RUNTIME_DIR}
            $<TARGET_FILE_DIR:OcisMILPNetNode>
  )
endif()

add_test(NAME standalone_node_load
  COMMAND "${NODE_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/test.js" --load-only
)
set_tests_properties(standalone_node_load PROPERTIES
  WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}
  ENVIRONMENT "OCIS_NODE_ADDON=$<TARGET_FILE:OcisMILPNetNode>"
)

add_test(NAME standalone_sj_sparsity_node
  COMMAND "${NODE_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/test.js"
)
set_tests_properties(standalone_sj_sparsity_node PROPERTIES
  WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}
  ENVIRONMENT "OCIS_NODE_ADDON=$<TARGET_FILE:OcisMILPNetNode>"
)
