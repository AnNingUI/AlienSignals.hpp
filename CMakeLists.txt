# ============================================================================
# CMakeLists.txt — CMake build for alien_signals (C++20 signal-based reactive core)
# ============================================================================
# Usage:
#   cmake -S . -B build        # or: -DALIEN_SIGNALS_BUILD_MODULE=OFF for header-only
#   cmake --build build
#   ctest --test-dir build
#
# Targets:
#   alien_signals::alien_signals  header-only interface library (always available)
#   alien_signals::mod            C++20 module library (needs CMake >= 3.28 + a
#                                 module-capable compiler: clang >= 16 / MSVC 17.5+ /
#                                 GCC >= 14); the module interface is GENERATED
#                                 from alien_signals.hxx at configure time, so no
#                                 external scripts are required
#   alien_signals_demo / alien_signals_test / alien_signals_bench
#
# Options:
#   ALIEN_SIGNALS_BUILD_MODULE   ON  (OFF on CMake < 3.28)
#   ALIEN_SIGNALS_BUILD_DEMO     ON
#   ALIEN_SIGNALS_BUILD_TESTS    ON
#   ALIEN_SIGNALS_BUILD_BENCH    OFF
#
# clangd users: CMAKE_EXPORT_COMPILE_COMMANDS is ON; point clangd at
# build/compile_commands.json.
# ============================================================================

cmake_minimum_required(VERSION 3.16)

project(alien_signals
  VERSION 0.1.0
  DESCRIPTION "C++20 signal-based reactive core (Vue 3.5 ReactiveNode port)"
  LANGUAGES CXX)

# ---------------------------------------------------------------------------
# Options
# ---------------------------------------------------------------------------
option(ALIEN_SIGNALS_BUILD_MODULE "Build the C++20 module interface" ON)
option(ALIEN_SIGNALS_BUILD_DEMO   "Build the module consumer demo" ON)
option(ALIEN_SIGNALS_BUILD_TESTS  "Build and register tests (CTest)" ON)
option(ALIEN_SIGNALS_BUILD_BENCH  "Build the benchmark executable" OFF)

if(CMAKE_VERSION VERSION_LESS 3.28 AND ALIEN_SIGNALS_BUILD_MODULE)
  message(WARNING
    "C++20 modules need CMake >= 3.28; disabling ALIEN_SIGNALS_BUILD_MODULE "
    "(header-only usage remains available).")
  set(ALIEN_SIGNALS_BUILD_MODULE OFF)
endif()

# GCC's -fmodules-ts on Windows: usable via MESON with gcc >= 16 using the
# all-header-unit workflow (see meson.build) — our Fn stores trivially
# copyable callables by memcpy, sidestepping gcc PR101140. CMake's gcc module
# path (module-mapper + GMF #include) still trips PR101140 / the GMF-into-
# consumer redefinition bug on Windows, so CMake falls back to header-only
# here; gcc 14+ on Linux may work with CMake.
if(ALIEN_SIGNALS_BUILD_MODULE AND CMAKE_CXX_COMPILER_ID STREQUAL "GNU" AND WIN32)
  message(WARNING
    "CMake + GCC C++20 modules on Windows/MinGW are not supported (gcc "
    "PR101140 placement-new misparse + GMF header redefinition); disabling "
    "ALIEN_SIGNALS_BUILD_MODULE (header-only usage remains available). "
    "Meson + gcc >= 16 supports modules on Windows; CMake + gcc 14+ on Linux "
    "may work.")
  set(ALIEN_SIGNALS_BUILD_MODULE OFF)
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# Source files are UTF-8 (comments contain non-ASCII); keep MSVC from
# misinterpreting them under the system codepage (avoids C4819).
if(MSVC)
  add_compile_options(/utf-8)
endif()

# ---------------------------------------------------------------------------
# Header-only interface library — always available, no module support needed
# ---------------------------------------------------------------------------
add_library(alien_signals INTERFACE)
add_library(alien_signals::alien_signals ALIAS alien_signals)
target_include_directories(alien_signals INTERFACE
  $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}>
  $<INSTALL_INTERFACE:include>)
target_compile_features(alien_signals INTERFACE cxx_std_20)

# ---------------------------------------------------------------------------
# C++20 module library
# ---------------------------------------------------------------------------
if(ALIEN_SIGNALS_BUILD_MODULE)
  set(CMAKE_CXX_SCAN_FOR_MODULES ON)

  # ---- generate alien_signals.cppm from alien_signals.hxx at configure time ----
  # Pure CMake string handling: no bash/PowerShell/Python required.
  set(AS_GEN_DIR "${CMAKE_CURRENT_BINARY_DIR}/generated")
  file(MAKE_DIRECTORY "${AS_GEN_DIR}")
  set(AS_CPPM "${AS_GEN_DIR}/alien_signals.cppm")

  file(READ "${CMAKE_CURRENT_SOURCE_DIR}/alien_signals.hxx" AS_HDR)
  string(ASCII 10 AS_NL)
  string(ASCII 13 AS_CR)
  string(REPLACE "${AS_CR}${AS_NL}" "${AS_NL}" AS_HDR "${AS_HDR}")   # CRLF -> LF
  string(REGEX REPLACE "#ifndef ALIEN_SIGNALS_HXX${AS_NL}#define ALIEN_SIGNALS_HXX${AS_NL}"
                       "" AS_HDR "${AS_HDR}")                        # drop guard head
  string(REGEX REPLACE "${AS_NL}#endif // ALIEN_SIGNALS_HXX"
                       "" AS_HDR "${AS_HDR}")                        # drop guard tail
  string(REPLACE "namespace alien_signals {"
                 "export module alien_signals;${AS_NL}${AS_NL}export namespace alien_signals {"
                 AS_HDR "${AS_HDR}")
  string(REPLACE "} // namespace alien_signals"
                 "} // export namespace alien_signals"
                 AS_HDR "${AS_HDR}")
  set(AS_BANNER
    "// ============================================================================${AS_NL}\
// alien_signals.cppm - C++20 module interface unit for the reactive core${AS_NL}\
// ============================================================================${AS_NL}\
// !!! GENERATED FILE - do not edit by hand !!!${AS_NL}\
// Generated by CMake from alien_signals.hxx (scripts/generate_module.{sh,ps1} for CLI)${AS_NL}\
// ============================================================================${AS_NL}${AS_NL}\
module;${AS_NL}${AS_NL}")
  file(WRITE "${AS_CPPM}" "${AS_BANNER}${AS_HDR}")

  add_library(alien_signals_mod)
  add_library(alien_signals::mod ALIAS alien_signals_mod)
  target_sources(alien_signals_mod PUBLIC FILE_SET CXX_MODULES FILES "${AS_CPPM}")
  target_include_directories(alien_signals_mod PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}>
    $<INSTALL_INTERFACE:include>)
  target_compile_features(alien_signals_mod PUBLIC cxx_std_20)
endif()

# ---------------------------------------------------------------------------
# Demo (imports the module)
# ---------------------------------------------------------------------------
if(ALIEN_SIGNALS_BUILD_MODULE AND ALIEN_SIGNALS_BUILD_DEMO)
  add_executable(alien_signals_demo test/module_demo.cpp)
  target_link_libraries(alien_signals_demo PRIVATE alien_signals::mod)
endif()

# ---------------------------------------------------------------------------
# Tests (CTest)
# ---------------------------------------------------------------------------
if(ALIEN_SIGNALS_BUILD_TESTS)
  enable_testing()
  add_executable(alien_signals_test test/test_comprehensive.cpp)
  target_link_libraries(alien_signals_test PRIVATE alien_signals::alien_signals)
  add_test(NAME alien_signals.correctness COMMAND alien_signals_test)

  # regression tests for the issues in ISSUES.zh.md
  add_executable(alien_signals_test_fixes test/test_fixes.cpp)
  target_link_libraries(alien_signals_test_fixes PRIVATE alien_signals::alien_signals)
  add_test(NAME alien_signals.fixes COMMAND alien_signals_test_fixes)
  if(TARGET alien_signals_demo)
    add_test(NAME alien_signals.demo COMMAND alien_signals_demo)
  endif()
endif()

# ---------------------------------------------------------------------------
# Benchmark
# ---------------------------------------------------------------------------
if(ALIEN_SIGNALS_BUILD_BENCH)
  add_executable(alien_signals_bench bench/bench.cpp)
  target_link_libraries(alien_signals_bench PRIVATE alien_signals::alien_signals)
endif()

# ---------------------------------------------------------------------------
# Install (header-only package: alien_signals::alien_signals)
# ---------------------------------------------------------------------------
include(GNUInstallDirs)
install(FILES alien_signals.hxx DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}")
install(TARGETS alien_signals EXPORT alien_signalsTargets)
install(EXPORT alien_signalsTargets
  FILE alien_signalsTargets.cmake
  NAMESPACE alien_signals::
  DESTINATION "${CMAKE_INSTALL_LIBDIR}/cmake/alien_signals")
file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/alien_signalsConfig.cmake"
  "include(\"\${CMAKE_CURRENT_LIST_DIR}/alien_signalsTargets.cmake\")\n")
install(FILES "${CMAKE_CURRENT_BINARY_DIR}/alien_signalsConfig.cmake"
  DESTINATION "${CMAKE_INSTALL_LIBDIR}/cmake/alien_signals")
