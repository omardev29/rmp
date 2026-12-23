# [dev] check_raylib (Omar, 2026-12-22): a Debug build asks what raylib does not -- a
# window before what needs one, a frame before what is drawn, a texture that has not been
# unloaded -- of every call the game and the framework make. tools/raylib_check.py reads
# the rules off raylib.h and says how; cmake/raylib_check_rules.h asks them.
#
#   rmp_raylib_check   the checked functions: raylib_check.c, written into the build tree
#   rmp_check_raylib(TARGET)   makes TARGET's own files call those: raylib_check.h goes
#                      before every one of them, and links it
#
# With the key off, in a release, or with no Python to write it, there is neither, and
# rmp_check_raylib() does nothing. raylib itself is compiled as ever.
set(RMP_RAYLIB_CHECK_DIR "${CMAKE_BINARY_DIR}/raylib_check")
if(TEMPLATE_DEV_CHECK_RAYLIB AND NOT PRODUCTION_BUILD)
  set(_rmp_raylib_h "${CMAKE_CURRENT_SOURCE_DIR}/thirdparty/raylib/src/raylib.h")
  set(_rmp_writes_it "${CMAKE_CURRENT_SOURCE_DIR}/tools/raylib_check.py")
  set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
    "${_rmp_raylib_h}" "${_rmp_writes_it}")
  if(TEMPLATE_PYTHON)
    execute_process(
      COMMAND "${TEMPLATE_PYTHON}" "${_rmp_writes_it}" check "${_rmp_raylib_h}" "${RMP_RAYLIB_CHECK_DIR}"
      RESULT_VARIABLE _rmp_wrote OUTPUT_VARIABLE _rmp_said ERROR_VARIABLE _rmp_said)
    if(NOT _rmp_wrote EQUAL 0)
      message(FATAL_ERROR "[dev] check_raylib = true, and tools/raylib_check.py could not write "
        "the checks:\n${_rmp_said}")
    endif()
    add_library(rmp_raylib_check STATIC "${RMP_RAYLIB_CHECK_DIR}/raylib_check.c")
    set_property(TARGET rmp_raylib_check PROPERTY C_STANDARD 99)
    target_include_directories(rmp_raylib_check PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/cmake")
    target_link_libraries(rmp_raylib_check PUBLIC raylib_static)
    rmp_apply_compile_flags(rmp_raylib_check)
    rmp_apply_warnings(rmp_raylib_check)
    message(STATUS "=== RAYLIB: every call is checked ([dev] check_raylib) ===")
  else()
    message(WARNING "[dev] check_raylib = true, and there is no Python 3.11 or later to write the "
      "checks with: this build does not have them.")
  endif()
endif()

function(rmp_check_raylib TARGET)
  if(NOT TARGET rmp_raylib_check)
    return()
  endif()
  set(_first "${RMP_RAYLIB_CHECK_DIR}/raylib_check.h")
  if(MSVC)
    set(_before "/FI${_first}")
  else()
    set(_before "SHELL:-include \"${_first}\"")
  endif()
  target_compile_options(${TARGET} PRIVATE "$<$<COMPILE_LANGUAGE:C,CXX>:${_before}>")
  target_compile_definitions(${TARGET} PRIVATE RMP_CHECK_RAYLIB=1)
  target_link_libraries(${TARGET} PRIVATE rmp_raylib_check)
endfunction()
