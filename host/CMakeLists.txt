# HostTools (read-only host registry) + FLTK query execution glue.
# Included from the root CMakeLists with one add_subdirectory(host) line, after
# openui_fltk exists: query.cpp is compiled into openui_fltk here, and the
# tests for both layers are declared here. No shell, no external process.
add_library(opensurface_host host_tools.cpp url_policy.cpp net.cpp feeds.cpp ics.cpp
  connectors.cpp connectors_config.cpp connectors_store.cpp)
find_package(Threads REQUIRED)
target_include_directories(opensurface_host PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(opensurface_host PUBLIC openui_core Threads::Threads)
if(MSVC)
  target_compile_options(opensurface_host PRIVATE /W4 /utf-8)
else()
  target_compile_options(opensurface_host PRIVATE -Wall -Wextra -Wpedantic)
endif()

if(TARGET openui_fltk)
  target_sources(openui_fltk PRIVATE ${CMAKE_SOURCE_DIR}/renderer/fltk/query.cpp)
  target_link_libraries(openui_fltk PUBLIC opensurface_host)
endif()

add_executable(host_tools_test tests/host_tools_test.cpp)
target_link_libraries(host_tools_test PRIVATE opensurface_host)

if(TARGET openui_fltk)
  add_executable(query_test tests/query_test.cpp)
  target_link_libraries(query_test PRIVATE openui_fltk)
  target_compile_definitions(query_test PRIVATE
    QUERY_TEST_LIBRARY="${CMAKE_SOURCE_DIR}/fixtures/upstream-1.0/library.json")

  add_executable(query_surface_test tests/query_surface_test.cpp)
  target_link_libraries(query_surface_test PRIVATE openui_fltk)
  target_compile_definitions(query_surface_test PRIVATE
    QUERY_TEST_LIBRARY="${CMAKE_SOURCE_DIR}/fixtures/upstream-1.0/library.json")
endif()

# modules.cpp is compiled by cli/CMakeLists.txt (opensurface_cli and modules_test); it needs the
# URL policy and the connectors that live in opensurface_host.
if(TARGET modules_test)
  target_link_libraries(modules_test PRIVATE opensurface_host)
endif()

# `connectors`: list, configure, test and call the connector modules by hand (see connectors_main.cpp).
add_executable(connectors connectors_main.cpp modules.cpp)
target_link_libraries(connectors PRIVATE opensurface_host)
set_target_properties(connectors PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")
if(MSVC)
  target_compile_options(connectors PRIVATE /W4 /utf-8)
else()
  target_compile_options(connectors PRIVATE -Wall -Wextra -Wpedantic)
endif()

# Connector unit tests: parsers, stores, hub, modules. No network, no curl (injected fetch function).
add_executable(connectors_test tests/connectors_test.cpp modules.cpp)
target_link_libraries(connectors_test PRIVATE opensurface_host)
target_compile_definitions(connectors_test PRIVATE CONNECTORS_TEST_DATA="${CMAKE_CURRENT_SOURCE_DIR}/tests/data")

# Example widgets (examples/widgets): load, pin, SAMPLE badge when unconfigured, data when configured.
if(TARGET opensurface_cli)
  add_executable(widgets_test tests/widgets_test.cpp)
  target_link_libraries(widgets_test PRIVATE opensurface_cli)
  target_compile_definitions(widgets_test PRIVATE
    OPENSURFACE_SOURCE_DIR="${CMAKE_SOURCE_DIR}"
    CONNECTORS_TEST_DATA="${CMAKE_CURRENT_SOURCE_DIR}/tests/data")
endif()
