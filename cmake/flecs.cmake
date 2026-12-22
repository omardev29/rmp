# Flecs (thirdparty/flecs), compiled into a game that asks for it (Omar,
# 2026-12-20): `[ecs] flecs = true` in rmp.toml, which tools/configure.py
# writes into cmake/generated/project.cmake as TEMPLATE_ECS_FLECS. An example
# has no .toml, so one whose code includes <flecs.h> gets it.
#
# One static library, `flecs`, made the first time something links it and
# out of `all`, so a tree where nothing does compiles none of it: 3.7 MB of C,
# with its warnings left out as every dependency's are. Its addons are
# configure.py's FLECS_ADDONS, PUBLIC, because flecs.h declares what they
# compiled and the game's code has to see the same; a desktop's debug build
# adds FLECS_DEBUG_ADDONS -- the REST server and the statistics the explorer
# at flecs.dev reads -- which never reach a release. raymob's CMake (Android)
# includes this file too; the iOS project lists flecs.c itself.

# The library, once per tree.
function(rmp_flecs_library ROOT)
  if(TARGET flecs)
    return()
  endif()
  add_library(flecs STATIC EXCLUDE_FROM_ALL "${ROOT}/thirdparty/flecs/flecs.c")
  set_property(TARGET flecs PROPERTY C_STANDARD 99)
  target_include_directories(flecs SYSTEM PUBLIC "${ROOT}/thirdparty/flecs")
  target_compile_definitions(flecs PUBLIC ${TEMPLATE_FLECS_ADDONS})
  if(NOT ANDROID AND NOT IOS AND NOT EMSCRIPTEN)
    foreach(_addon IN LISTS TEMPLATE_FLECS_DEBUG_ADDONS)
      target_compile_definitions(flecs PUBLIC "$<$<CONFIG:Debug>:${_addon}>")
    endforeach()
    # The REST server's sockets, on Windows a library of their own.
    if(WIN32)
      target_link_libraries(flecs PUBLIC "$<$<CONFIG:Debug>:ws2_32>")
    endif()
  endif()
  # Under ThreadSanitizer its statistics are counted atomically, Flecs's own
  # switch: with plain ints, fifteen of its eighteen reports were those (Omar,
  # 2026-12-22; cmake/sanitizer_hooks.c has the rest). No other build pays.
  if("thread" IN_LIST RMP_SANITIZE_APPLIED)
    target_compile_definitions(flecs PUBLIC FLECS_ACCURATE_COUNTERS)
  endif()
  target_compile_options(flecs PRIVATE "$<IF:$<C_COMPILER_ID:MSVC>,/w,-w>")
  # Its default OS layer runs worker threads when a game asks for them.
  set(THREADS_PREFER_PTHREAD_FLAG ON)
  find_package(Threads QUIET)
  if(Threads_FOUND)
    target_link_libraries(flecs PUBLIC Threads::Threads)
  endif()
  # The same optimisation as the game: a release links one LTO archive with
  # another only when both carry it (CMake's IPO is per target).
  if(COMMAND rmp_apply_compile_flags)
    rmp_apply_compile_flags(flecs)
  endif()
endfunction()

# Whether the C and C++ of `DIR` include <flecs.h>: its src/ and include/,
# without the framework's own. Read when CMake configures -- a new source
# file configures again (the game's own glob says CONFIGURE_DEPENDS), an
# edit to one does not.
function(rmp_includes_flecs DIR OUT)
  file(GLOB_RECURSE _files
    "${DIR}/src/*.cpp" "${DIR}/src/*.c" "${DIR}/src/*.h" "${DIR}/src/*.hpp"
    "${DIR}/include/*.h" "${DIR}/include/*.hpp")
  list(FILTER _files EXCLUDE REGEX "/src/rmp/|/include/rmp/")
  set(_found FALSE)
  foreach(_file IN LISTS _files)
    file(STRINGS "${_file}" _hits REGEX "^[ \t]*#[ \t]*include[ \t]*[<\"]flecs\\.h[>\"]")
    if(_hits)
      set(_found TRUE)
      break()
    endif()
  endforeach()
  set(${OUT} ${_found} PARENT_SCOPE)
endfunction()

# Flecs for the game or the example `NAME` built from `DIR`, when it is asked
# for -- and a game whose code includes <flecs.h> while its .toml does not ask
# is stopped here, with the line to write, instead of at the link.
function(rmp_game_flecs NAME DIR ROOT IS_GAME)
  rmp_includes_flecs("${DIR}" _includes)
  if(IS_GAME)
    set(_wanted ${TEMPLATE_ECS_FLECS})
    if(_includes AND NOT _wanted)
      message(FATAL_ERROR
        "The game's code includes <flecs.h>, and rmp.toml does not ask for Flecs. Add\n"
        "  [ecs]\n  flecs = true\nto rmp.toml, and Flecs is compiled into the game.")
    endif()
  else()
    set(_wanted ${_includes})
  endif()
  if(_wanted)
    rmp_flecs_library("${ROOT}")
    target_link_libraries(${NAME} PRIVATE flecs)
  endif()
endfunction()
