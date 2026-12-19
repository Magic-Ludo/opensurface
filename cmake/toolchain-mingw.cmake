# Cross-compilation Linux/WSL -> Windows x86_64 avec mingw-w64 (variante posix, C++20).
#
#   cmake -S . -B build-win -DCMAKE_TOOLCHAIN_FILE=cmake/toolchain-mingw.cmake
#   cmake --build build-win -j --target opensurface
#
# Paquets Debian/Ubuntu : g++-mingw-w64-x86-64-posix (la variante « win32 » n'a pas std::thread
# ni std::mutex complets ; FLTK 1.4 et le C++20 demandent « posix »).
#
# Without root rights, the .deb packages can be extracted into a prefix (dpkg -x): then give
# that prefix with -DOPENSURFACE_MINGW_ROOT=<prefix>/usr or the environment variable
# OPENSURFACE_MINGW_ROOT. The gcc compiler relocates itself from its own path.
#
# Choice: FLTK is built by FetchContent (root CMakeLists), everything is linked statically
# (-static) pour que opensurface.exe n'ait besoin d'aucune DLL de mingw, y compris
# libwinpthread. Only the Windows system DLLs (user32, gdi32, ws2_32...) stay dynamic.

set(CMAKE_SYSTEM_NAME Windows)
set(CMAKE_SYSTEM_PROCESSOR x86_64)

set(_mingw_triple x86_64-w64-mingw32)

# Optional prefix (see the header). It finds the tools AND locates the sysroot.
if(NOT OPENSURFACE_MINGW_ROOT AND DEFINED ENV{OPENSURFACE_MINGW_ROOT})
  set(OPENSURFACE_MINGW_ROOT "$ENV{OPENSURFACE_MINGW_ROOT}")
endif()
set(_mingw_hints)
if(OPENSURFACE_MINGW_ROOT)
  list(APPEND _mingw_hints "${OPENSURFACE_MINGW_ROOT}/bin")
endif()

find_program(OPENSURFACE_MINGW_CXX NAMES ${_mingw_triple}-g++-posix HINTS ${_mingw_hints})
find_program(OPENSURFACE_MINGW_CC  NAMES ${_mingw_triple}-gcc-posix HINTS ${_mingw_hints})
find_program(OPENSURFACE_MINGW_RC  NAMES ${_mingw_triple}-windres    HINTS ${_mingw_hints})
if(NOT OPENSURFACE_MINGW_CXX OR NOT OPENSURFACE_MINGW_CC)
  message(FATAL_ERROR
    "mingw-w64 (posix variant) not found: install g++-mingw-w64-x86-64-posix, "
    "or give -DOPENSURFACE_MINGW_ROOT=<prefix>/usr.")
endif()
set(CMAKE_C_COMPILER   "${OPENSURFACE_MINGW_CC}")
set(CMAKE_CXX_COMPILER "${OPENSURFACE_MINGW_CXX}")
if(OPENSURFACE_MINGW_RC)
  set(CMAKE_RC_COMPILER "${OPENSURFACE_MINGW_RC}")
endif()

# Search root of the target libraries/headers: never those of the Linux host.
set(_mingw_sysroot "/usr/${_mingw_triple}")
if(OPENSURFACE_MINGW_ROOT AND EXISTS "${OPENSURFACE_MINGW_ROOT}/${_mingw_triple}")
  set(_mingw_sysroot "${OPENSURFACE_MINGW_ROOT}/${_mingw_triple}")
endif()
set(CMAKE_FIND_ROOT_PATH "${_mingw_sysroot}")
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE ONLY)

# Static linking: the C++/gcc library and winpthread included in the .exe.
set(CMAKE_EXE_LINKER_FLAGS_INIT "-static -static-libgcc -static-libstdc++")
set(CMAKE_SHARED_LINKER_FLAGS_INIT "-static-libgcc -static-libstdc++")

# The produced .exe files do not run on the host: try_run makes no sense, and FLTK tests
# functions with try_compile only.
set(CMAKE_CROSSCOMPILING_EMULATOR "" CACHE STRING "Set 'wine64' to run the tests with Wine")

# Windows 10 (1803+) ships curl.exe in System32; the Windows 10 API is targeted.
set(CMAKE_C_FLAGS_INIT "-D_WIN32_WINNT=0x0A00 -DWINVER=0x0A00")
set(CMAKE_CXX_FLAGS_INIT "-D_WIN32_WINNT=0x0A00 -DWINVER=0x0A00")
