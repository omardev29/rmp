# What makes the second build shorter than the first, and a line changed in a game quick to try:
# ccache, and precompiled headers. Neither changes what is built.
#
#   ccache  always, when it is installed. In a game, the framework's own files are compiled once for
#           every game on the machine: RMP_CCACHE_SHARED below.
#   PCH     [dev] pch = true, in a Debug build. The game's files start with rmp's headers read
#           already; the framework's do too when there is no ccache, and not when there is, because
#           a precompiled header belongs to one folder and would end the sharing.
#
# Releases, the web and the `lint` preset (which clang-tidy reads, of another version than the
# compiler's) have no precompiled header: a file that forgot an #include is found there.

option(RMP_PCH "Precompiled headers, where [dev] pch in rmp.toml asks for them" ON)

find_program(CCACHE_PROGRAM ccache)

# In a game, the framework, raylib and the rest of thirdparty/ are the same files as in the next
# game, in another folder. ccache takes the folder into account in two ways: the absolute paths in
# the command, which base_dir makes relative, and the folder in the debug information, which
# hash_dir counts. So a hit from another game names that game's folder to a debugger, for the
# framework's files and never for the game's own: rmp_game_ccache() gives those the plain ccache.
# The framework's repository has worktrees, and a sanitizer's report there must name the right one.
if(CCACHE_PROGRAM)
  if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/tests/configure_test.py")
    set(RMP_CCACHE_SHARED OFF)
  else()
    set(RMP_CCACHE_SHARED ON)
  endif()
  if(RMP_CCACHE_SHARED)
    set(_ccache "${CMAKE_COMMAND}" -E env "CCACHE_BASEDIR=${CMAKE_CURRENT_SOURCE_DIR}" CCACHE_NOHASHDIR=1
        "${CCACHE_PROGRAM}")
  else()
    set(_ccache "${CCACHE_PROGRAM}")
  endif()
  set(CMAKE_C_COMPILER_LAUNCHER ${_ccache})
  set(CMAKE_CXX_COMPILER_LAUNCHER ${_ccache})
endif()

if(TEMPLATE_DEV_PCH AND RMP_PCH AND NOT PRODUCTION_BUILD AND NOT EMSCRIPTEN)
  set(RMP_PCH_ON TRUE)
else()
  set(RMP_PCH_ON FALSE)
endif()

# <windows.h> and raylib.h declare the same names (Rectangle, CloseWindow), so a file that has the
# first cannot start with the second.
function(_rmp_pch_skips_windows_h)
  foreach(_file ${ARGN})
    if(NOT IS_ABSOLUTE "${_file}")
      set(_file "${CMAKE_CURRENT_SOURCE_DIR}/${_file}")
    endif()
    if(_file MATCHES "\\.(cpp|cc|cxx)$" AND EXISTS "${_file}")
      file(STRINGS "${_file}" _found REGEX "^[ \t]*#[ \t]*include[ \t]*[<\"][Ww]indows\\.h" LIMIT_COUNT 1)
      if(_found)
        set_source_files_properties("${_file}" PROPERTIES SKIP_PRECOMPILE_HEADERS ON)
      endif()
    endif()
  endforeach()
endfunction()

# _rmp_pch(TARGET HEADER...): <HEADER>... precompiled for TARGET's C++. $<ANGLE-R> is a `>` that
# does not end the expression.
function(_rmp_pch TARGET)
  set(_headers "")
  foreach(_header ${ARGN})
    list(APPEND _headers "$<$<COMPILE_LANGUAGE:CXX>:<${_header}$<ANGLE-R>>")
  endforeach()
  target_precompile_headers(${TARGET} PRIVATE ${_headers})
  get_target_property(_sources ${TARGET} SOURCES)
  _rmp_pch_skips_windows_h(${_sources})
endfunction()

# The framework's library: what most of its files start with.
function(rmp_library_speed)
  if(RMP_PCH_ON AND NOT CCACHE_PROGRAM)
    _rmp_pch(rmp algorithm array cmath cstdint cstdio cstdlib functional limits memory optional span
             string string_view unordered_map utility vector raylib.h rmp/object.h)
  endif()
endfunction()

# The game's own files. pch_defines and time_macros are what ccache asks to be told before it keeps
# a file that starts with a precompiled header.
function(rmp_game_speed TARGET)
  if(CCACHE_PROGRAM)
    if(RMP_PCH_ON)
      set(_own "${CMAKE_COMMAND}" -E env "CCACHE_SLOPPINESS=pch_defines,time_macros" "${CCACHE_PROGRAM}")
    else()
      set(_own "${CCACHE_PROGRAM}")
    endif()
    set_property(TARGET ${TARGET} PROPERTY CXX_COMPILER_LAUNCHER "${_own}")
  endif()
  if(RMP_PCH_ON)
    _rmp_pch(${TARGET} rmp/app.h rmp/scene.h rmp/object.h rmp/behavior.h rmp/ui.h rmp/input.h rmp/audio.h)
  endif()
endfunction()
