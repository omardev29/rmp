# tests/perf.cmake -- the performance suite's two programs, for
# tools/perf_check.py (`rmp test perf`, CI's perf job).
#
# Built only when asked for, in the tree perf_check.py configures: a release (PRODUCTION_BUILD=ON, the optimisation and the LTO a
# player gets) on raylib's software renderer (PLATFORM=Memory), which needs
# no GPU, no window and no display, so the same run counts the same
# instructions on any runner.
#
#   perf_rmp     tests/perf/perf_rmp.cpp: each case the way a game writes it
#   perf_raylib  tests/perf/perf_raylib.c: the same case in plain raylib
option(RMP_PERF "Build the performance suite's programs (tools/perf_check.py)" OFF)
if(RMP_PERF)
  set(_perf "${CMAKE_CURRENT_SOURCE_DIR}/tests/perf")

  add_executable(perf_rmp "${_perf}/perf_rmp.cpp" "${CMAKE_CURRENT_SOURCE_DIR}/src/rmp/app/app.cpp")
  set_property(TARGET perf_rmp PROPERTY CXX_STANDARD 20)
  target_link_libraries(perf_rmp PRIVATE rmp)
  # An absolute path: a release reads ./resources/ beside the binary, and the
  # suite's one picture is here.
  target_compile_definitions(perf_rmp PRIVATE RMP_RESOURCES_PATH="${_perf}/resources/")
  rmp_apply_compile_flags(perf_rmp)
  rmp_apply_link_flags(perf_rmp)
  rmp_apply_warnings(perf_rmp)
  # PERF_ALLOCS counts the C libraries' too: every malloc() of the program goes
  # through perf_rmp.cpp's. A linker that reads --wrap, which is ELF's.
  if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    target_compile_definitions(perf_rmp PRIVATE RMP_PERF_WRAPS_MALLOC=1)
    target_link_options(perf_rmp PRIVATE -Wl,--wrap=malloc,--wrap=calloc,--wrap=realloc)
  endif()

  add_executable(perf_raylib "${_perf}/perf_raylib.c")
  set_property(TARGET perf_raylib PROPERTY C_STANDARD 11)
  target_link_libraries(perf_raylib PRIVATE raylib_static)
  if(NOT RMP_MSVC_ABI)
    target_link_libraries(perf_raylib PRIVATE m)
  endif()
  target_compile_definitions(perf_raylib PRIVATE RMP_PERF_RESOURCES="${_perf}/resources/")
  rmp_apply_compile_flags(perf_raylib)
  rmp_apply_link_flags(perf_raylib)
  rmp_apply_warnings(perf_raylib)
endif()
