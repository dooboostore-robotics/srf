cmake_minimum_required(VERSION 3.25)
project(srf VERSION 0.0.1 LANGUAGES CXX)

if(PROJECT_IS_TOP_LEVEL)
  set(CMAKE_CXX_STANDARD 20)
  set(CMAKE_CXX_STANDARD_REQUIRED ON)
  set(CMAKE_CXX_EXTENSIONS OFF)
  set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
  set(CMAKE_POSITION_INDEPENDENT_CODE ON)
  # GCC 15 + libstdc++ variant -O2 inlining false positives (inside the standard library).
  if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
    add_compile_options(-Wno-free-nonheap-object -Wno-psabi)
  endif()
  # Checked build: -DSRF_SANITIZE=thread | address | undefined
  set(SRF_SANITIZE "" CACHE STRING "Sanitizer: thread, address, undefined (empty = off)")
  if(SRF_SANITIZE)
    add_compile_options(-fsanitize=${SRF_SANITIZE} -fno-omit-frame-pointer -g)
    add_link_options(-fsanitize=${SRF_SANITIZE})
    message(STATUS "srf: sanitizer = ${SRF_SANITIZE}")
  endif()
  include(CTest)
endif()

option(SRF_BUILD_TESTS "Build tests" ${PROJECT_IS_TOP_LEVEL})
option(SRF_BUILD_TOOLS "Build the srf command" ON)

# srf engine: from the parent project, or a srf-engine checkout (default: next to srf).
if(NOT TARGET srf_engine::srf_engine)
  set(SRF_ENGINE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../srf-engine" CACHE PATH "srf-engine checkout (fetched from GitHub when missing)")
  set(SRF_ENGINE_GIT_TAG "main" CACHE STRING "srf-engine branch or tag to fetch when there is no checkout")
  if(EXISTS "${SRF_ENGINE_DIR}/CMakeLists.txt")
    add_subdirectory(${SRF_ENGINE_DIR} engine)
  else()  # not next to this repo: fetch it once on the first configure
    include(FetchContent)
    FetchContent_Declare(srf_engine GIT_REPOSITORY https://github.com/dooboostore-robotics/srf-engine.git GIT_TAG ${SRF_ENGINE_GIT_TAG} GIT_SHALLOW TRUE)
    FetchContent_MakeAvailable(srf_engine)
  endif()
endif()
get_target_property(SRF_ENGINE_SOURCE_DIR srf_engine SOURCE_DIR)

# srf::bag — MCAP record / replay (like rosbag2_cpp). Apps link it to record in-process; `srf bag` uses it too.
# srf-viz may have added the library already (its Bag panel, without the command): then only the rest is built here.
if(NOT TARGET srf_bag)
find_package(Threads REQUIRED)
add_library(srf_bag STATIC
  src/bag/mcap.cpp
  src/bag/recorder.cpp
  src/bag/player.cpp
  src/bag/bag_node.cpp)
add_library(srf::bag ALIAS srf_bag)
target_include_directories(srf_bag PUBLIC
  $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
  $<INSTALL_INTERFACE:include>)
target_link_libraries(srf_bag PUBLIC srf_engine::srf_engine Threads::Threads)
target_compile_options(srf_bag PRIVATE -Wall -Wextra -Wpedantic)
srf_engine_translations(srf_bag)  # artifacts/lang: srf::bag 와 srf 명령의 글
# zstd compression (optional): with it, `--compress zstd` writes and reads compressed chunks.
find_path(ZSTD_INCLUDE_DIR zstd.h HINTS /opt/homebrew/include /usr/local/include)
find_library(ZSTD_LIBRARY zstd HINTS /opt/homebrew/lib /usr/local/lib)
if(ZSTD_INCLUDE_DIR AND ZSTD_LIBRARY)
  target_include_directories(srf_bag PRIVATE ${ZSTD_INCLUDE_DIR})
  target_link_libraries(srf_bag PRIVATE ${ZSTD_LIBRARY})
  target_compile_definitions(srf_bag PRIVATE SRF_BAG_HAS_ZSTD=1)
else()
  message(STATUS "srf bag: zstd not found — recording without compression")
endif()
install(TARGETS srf_bag ARCHIVE DESTINATION lib)
install(DIRECTORY include/ DESTINATION include)
endif()

if(SRF_BUILD_TESTS AND NOT TARGET srf_bag_tests)
  add_executable(srf_bag_tests tests/test_bag.cpp tests/test_echo.cpp tests/test_param.cpp src/cli/app/server.cpp src/cli/common.cpp src/cli/terminal.cpp src/cli/param/param.cpp src/cli/topic/echo.cpp src/cli/bag/export.cpp src/cli/bag/report.cpp src/cli/bag/summary.cpp
    ${SRF_ENGINE_SOURCE_DIR}/tests/test_main.cpp)
  target_include_directories(srf_bag_tests PRIVATE ${SRF_ENGINE_SOURCE_DIR}/tests)
  target_link_libraries(srf_bag_tests PRIVATE srf::bag)
  add_test(NAME srf_bag_tests COMMAND srf_bag_tests)
  add_test(NAME srf_translations COMMAND python3 ${SRF_ENGINE_SOURCE_DIR}/tools/check_translations.py ${CMAKE_CURRENT_SOURCE_DIR})
endif()

# The `srf` command: one executable, one folder per sub-command (bag/, topic/, service/, param/).
if(SRF_BUILD_TOOLS AND NOT TARGET srf_cli)
  add_executable(srf_cli
    src/main.cpp
    src/cli/common.cpp
    src/cli/terminal.cpp
    src/cli/bag/record.cpp
    src/cli/bag/play.cpp
    src/cli/bag/info.cpp
    src/cli/bag/export.cpp
    src/cli/bag/report.cpp
    src/cli/bag/summary.cpp
    src/cli/topic/list.cpp
    src/cli/topic/hz.cpp
    src/cli/topic/echo.cpp
    src/cli/topic/relay.cpp
    src/cli/topic/info.cpp
    src/cli/app/collect.cpp
    src/cli/app/list.cpp
    src/cli/app/info.cpp
    src/cli/app/graph.cpp
    src/cli/app/run.cpp
    src/cli/app/server.cpp
    src/cli/service/call.cpp
    src/cli/key/key.cpp
    src/cli/param/param.cpp)
  set_target_properties(srf_cli PROPERTIES OUTPUT_NAME srf)
  target_include_directories(srf_cli PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src/cli)
  target_link_libraries(srf_cli PRIVATE srf::bag srf_engine::srf_engine)
  target_compile_options(srf_cli PRIVATE -Wall -Wextra)
  install(TARGETS srf_cli RUNTIME DESTINATION bin)
endif()

# Workspace build: when srf is the top-level project and other srf repos sit next to it,
# build them too (navigation, arm, viewers, simulator) — one build directory for the whole stack.
if(PROJECT_IS_TOP_LEVEL)
  set(SRF_NAV_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../srf-nav" CACHE PATH "srf-nav checkout (optional)")
  set(SRF_MANIPULATION_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../srf-manipulation" CACHE PATH "srf-manipulation checkout (optional)")
  if(EXISTS "${SRF_NAV_DIR}/CMakeLists.txt")
    add_subdirectory(${SRF_NAV_DIR} nav)
  endif()
  if(EXISTS "${SRF_MANIPULATION_DIR}/CMakeLists.txt")
    add_subdirectory(${SRF_MANIPULATION_DIR} manipulation)
  endif()
  set(SRF_VIZ_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../srf-viz" CACHE PATH "srf-viz checkout (optional)")
  set(SRF_SIMULATOR_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../srf-simulator" CACHE PATH "srf-simulator checkout (optional)")
  if(EXISTS "${SRF_VIZ_DIR}/CMakeLists.txt")
    add_subdirectory(${SRF_VIZ_DIR} viz)
  endif()
  if(EXISTS "${SRF_SIMULATOR_DIR}/CMakeLists.txt")
    add_subdirectory(${SRF_SIMULATOR_DIR} simulator)
  endif()
  if(TARGET srf_perf)
    target_link_libraries(srf_perf PRIVATE srf::bag)
    target_compile_definitions(srf_perf PRIVATE SRF_PERF_WITH_BAG=1)
    if(TARGET srf_simulator::assets)
      target_link_libraries(srf_perf PRIVATE srf_simulator::assets)
      target_compile_definitions(srf_perf PRIVATE SRF_PERF_WITH_SIMULATOR=1)
    endif()
  endif()
endif()
