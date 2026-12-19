# opensurface — demo (replay), pin/run/list/unpin and --live binary.
# Network only in --live, through the curl subprocess of cli/live.cpp (never
# from a widget); no shell, no script execution from any widget.
# Everything but main(), shared with the tests.
add_library(opensurface_cli STATIC library.cpp prompt.cpp client.cpp conversation.cpp session.cpp
  owidget.cpp pin.cpp live.cpp config.cpp term.cpp stream_echo.cpp tui/grid.cpp tui/model.cpp tui/view.cpp tui/terminal.cpp
  tui/app.cpp ${CMAKE_SOURCE_DIR}/host/modules.cpp)
target_include_directories(opensurface_cli PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(opensurface_cli PUBLIC openui_fltk)

add_executable(opensurface opensurface.cpp edit.cpp setup.cpp doctor.cpp help.cpp)
target_link_libraries(opensurface PRIVATE opensurface_cli)
if(WIN32)
  target_link_libraries(opensurface PRIVATE shell32)  # CommandLineToArgvW (UTF-8 dans main)
endif()
set_target_properties(opensurface PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")
# No compiled absolute path: scenes/ and the libraries are resolved at run time
# relative to the executable (cli/opensurface.cpp), --scenes/--library force one.
foreach(target opensurface_cli opensurface)
  if(MSVC)
    target_compile_options(${target} PRIVATE /W4 /utf-8)
  else()
    target_compile_options(${target} PRIVATE -Wall -Wextra -Wpedantic)
  endif()
endforeach()

# Tests (temporary directories, fake tools and transports, no network, no real key).
add_executable(modules_test ${CMAKE_SOURCE_DIR}/host/modules_test.cpp ${CMAKE_SOURCE_DIR}/host/modules.cpp
  ${CMAKE_SOURCE_DIR}/host/host_tools.cpp)
target_link_libraries(modules_test PRIVATE openui_core)
add_executable(config_test config_test.cpp setup.cpp doctor.cpp)
target_link_libraries(config_test PRIVATE opensurface_cli)
if(WIN32)
  target_link_libraries(config_test PRIVATE shell32)
endif()
# Prompt generation and conversation: no display needed.
foreach(test prompt_test conversation_test)
  add_executable(${test} ${test}.cpp)
  target_link_libraries(${test} PRIVATE opensurface_cli)
  target_compile_definitions(${test} PRIVATE OPENSURFACE_SOURCE_DIR="${CMAKE_SOURCE_DIR}")
endforeach()
# Help layout at several terminal widths: no display needed.
add_executable(help_test help_test.cpp help.cpp)
target_link_libraries(help_test PRIVATE opensurface_cli)
# The --stream console echo: no display needed.
add_executable(stream_test stream_test.cpp)
target_link_libraries(stream_test PRIVATE opensurface_cli)
# The connect and total limits of the LLM transport, against a local socket server (POSIX; skipped on Windows).
add_executable(transport_test transport_test.cpp)
target_link_libraries(transport_test PRIVATE opensurface_cli)
# Full-screen TUI: pure grid rendering and key-sequence tests, no display and no terminal needed.
add_executable(tui_test tui/tui_test.cpp)
target_link_libraries(tui_test PRIVATE opensurface_cli)
# The live session on a real Surface (needs a display): actions, and the client features the
# system prompt is built from.
add_executable(live_test live_test.cpp)
target_link_libraries(live_test PRIVATE opensurface_cli)
target_compile_definitions(live_test PRIVATE OPENSURFACE_SOURCE_DIR="${CMAKE_SOURCE_DIR}")
