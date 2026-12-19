cmake_minimum_required(VERSION 3.20)
project(opensurface VERSION 0.0.1 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Release)
endif()

option(OPENSURFACE_SANITIZE "Build with ASan+UBSan (Linux/GCC/Clang)" OFF)

add_library(openui_core
  core/src/js.cpp
  core/src/parse.cpp
  core/src/eval.cpp)
target_include_directories(openui_core PUBLIC core/include third_party)
if(MSVC)
  target_compile_options(openui_core PRIVATE /W4 /utf-8)
else()
  target_compile_options(openui_core PRIVATE -Wall -Wextra -Wpedantic)
endif()
if(OPENSURFACE_SANITIZE AND NOT MSVC)
  target_compile_options(openui_core PUBLIC -fsanitize=address,undefined -fno-omit-frame-pointer)
  target_link_options(openui_core PUBLIC -fsanitize=address,undefined)
endif()

add_executable(conformance tools/conformance.cpp)
target_link_libraries(conformance PRIVATE openui_core)

add_executable(scenecheck tools/scenecheck.cpp)
target_link_libraries(scenecheck PRIVATE openui_core)

add_executable(fuzz tools/fuzz.cpp)
target_link_libraries(fuzz PRIVATE openui_core)

# ───────────── FLTK renderer + spike (optional) ─────────────
option(OPENSURFACE_BUILD_FLTK "Build the FLTK renderer and the spike" ON)
if(OPENSURFACE_BUILD_FLTK)
  include(FetchContent)
  set(FLTK_BUILD_TEST OFF CACHE BOOL "" FORCE)
  set(FLTK_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
  set(FLTK_BUILD_FLUID OFF CACHE BOOL "" FORCE)
  set(FLTK_BUILD_FLTK_OPTIONS OFF CACHE BOOL "" FORCE)
  set(FLTK_BUILD_GL OFF CACHE BOOL "" FORCE)
  set(FLTK_BUILD_FORMS OFF CACHE BOOL "" FORCE)
  set(FLTK_BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
  FetchContent_Declare(fltk
    GIT_REPOSITORY https://github.com/fltk/fltk.git
    GIT_TAG release-1.4.5
    GIT_SHALLOW TRUE)
  FetchContent_MakeAvailable(fltk)

  add_library(openui_fltk
    renderer/fltk/openui_fltk.cpp renderer/fltk/theme.cpp renderer/fltk/floatwin.cpp
    renderer/fltk/components/base.cpp
    renderer/fltk/components/bindings.cpp
    renderer/fltk/components/buttons.cpp
    renderer/fltk/components/charts.cpp
    renderer/fltk/components/choices.cpp
    renderer/fltk/components/disclosure.cpp
    renderer/fltk/components/forms.cpp
    renderer/fltk/components/layout.cpp
    renderer/fltk/components/markdown.cpp
    renderer/fltk/components/table.cpp
    renderer/fltk/components/text.cpp)
  target_include_directories(openui_fltk PUBLIC renderer/fltk)
  target_link_libraries(openui_fltk PUBLIC openui_core fltk)

  # scenecheck calls openui_fltk::bindSignatureProps, so it links the renderer library too.
  target_link_libraries(scenecheck PRIVATE openui_fltk)

  # Measured component report (no display needed: it only queries the registry).
  add_executable(components_report tools/components_report.cpp)
  target_link_libraries(components_report PRIVATE openui_fltk)

  # Component selftest (upstream library, Xvfb): replaces components/run_selftest.sh.
  add_executable(components_selftest renderer/fltk/components/selftest.cpp)
  target_link_libraries(components_selftest PRIVATE openui_fltk fltk_images)
  target_compile_definitions(components_selftest PRIVATE SOURCE_DIR="${CMAKE_SOURCE_DIR}")

  # Floating window + theme checks (need a display; see renderer/fltk/tests/pin_x11.sh for X11/xprop).
  add_executable(floatwin_selftest renderer/fltk/floatwin_selftest.cpp)
  target_link_libraries(floatwin_selftest PRIVATE openui_fltk)
  target_compile_definitions(floatwin_selftest PRIVATE
    OPENSURFACE_DEFAULT_SCENE="${CMAKE_SOURCE_DIR}/scenes/06-showcase"
    OPENSURFACE_DEFAULT_LIBRARY="${CMAKE_SOURCE_DIR}/fixtures/upstream-1.0/library.json")
  find_package(X11 QUIET)
  if(X11_FOUND AND UNIX AND NOT APPLE)
    # A bare-bones EWMH window manager so Xvfb can answer _NET_WM_STATE requests in tests.
    add_executable(ewmh_stub_wm renderer/fltk/tests/ewmh_stub_wm.cpp)
    target_link_libraries(ewmh_stub_wm PRIVATE ${X11_LIBRARIES})
    target_include_directories(ewmh_stub_wm PRIVATE ${X11_INCLUDE_DIR})
  endif()

  add_executable(spike examples/spike_main.cpp)
  target_link_libraries(spike PRIVATE openui_fltk)
  target_compile_definitions(spike PRIVATE
    OPENSURFACE_SPIKE_LIB="${CMAKE_SOURCE_DIR}/examples/spike.library.json"
    OPENSURFACE_SPIKE_DOC="${CMAKE_SOURCE_DIR}/examples/spike.oui")

  add_subdirectory(cli)
  add_subdirectory(host)
endif()
