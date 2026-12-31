# Whether the compiler knows the C++ that [project] cpp_version asks for, right after project() has
# found it: a wrong one is said here, in a second, and not by an error in somebody else's header
# after a minute of compiling.
#
# The oldest version of each compiler is CPP_MINIMUMS' (tools/configure.py), and it goes by the
# compiler and never by the system it runs on. A compiler of a version that is right may have beside
# it the C++ library of another one -- Clang takes the GCC's it finds on Linux and Visual Studio's on
# Windows -- so what that version of C++ has is compiled too: cmake/cpp_version_probe.cpp. Not in a
# tree that builds nothing (the `lint` preset): clang-tidy reads what that compiler cannot build.
option(RMP_CPP_VERSION_PROBE "Compile what [project] cpp_version needs before anything else" ON)
mark_as_advanced(RMP_CPP_VERSION_PROBE)

# The name of this compiler in CPP_MINIMUMS, in OUT; empty for one that nobody here has tried.
function(_rmp_cpp_compiler OUT)
  set(_name "")
  if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
    set(_name "GCC")
  elseif(CMAKE_CXX_COMPILER_ID STREQUAL "AppleClang")
    set(_name "Apple Clang")
  elseif(CMAKE_CXX_COMPILER_ID STREQUAL "MSVC")
    set(_name "MSVC")
  elseif(CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
    set(_name "Clang")
  endif()
  set(${OUT} "${_name}" PARENT_SCOPE)
endfunction()

# rmp_check_cpp_version(ROOT): stops the configure when the compiler is too old.
function(rmp_check_cpp_version ROOT)
  string(CONCAT _what_to_do
    "  What to do, one of these:\n"
    "    - install a newer compiler (`rmp doctor` says which one is found)\n"
    "    - choose another that is installed, with [dev] compiler in rmp.toml or the variable CXX\n")
  if(TEMPLATE_CPP_VERSION GREATER 20)
    string(APPEND _what_to_do "    - write cpp_version = 20 in [project] of rmp.toml\n")
  endif()
  string(APPEND _what_to_do
    "  A build folder keeps its compiler: `rmp clean` before the next build.")
  set(_this "${CMAKE_CXX_COMPILER_ID} ${CMAKE_CXX_COMPILER_VERSION} (${CMAKE_CXX_COMPILER})")

  _rmp_cpp_compiler(_name)
  if(_name STREQUAL "")
    message(WARNING "This compiler is ${_this}, which rmp has never been built with. GCC, Clang, "
      "Apple's Clang and Microsoft's are the ones that are.")
  else()
    list(FIND TEMPLATE_CPP_COMPILERS "${_name}" _at)
    list(GET TEMPLATE_CPP_MINIMUMS ${_at} _oldest)
    list(GET TEMPLATE_CPP_MINIMUMS_SAID ${_at} _said)
    if(CMAKE_CXX_COMPILER_VERSION VERSION_LESS _oldest)
      message(FATAL_ERROR "The compiler is too old for C++${TEMPLATE_CPP_VERSION}.\n"
        "  It is ${_this}, and the oldest that works is ${_said}.\n${_what_to_do}")
    endif()
  endif()

  if(NOT RMP_CPP_VERSION_PROBE)
    return()
  endif()
  if(DEFINED RMP_CPP_VERSION_WORKS AND RMP_CPP_VERSION_WORKS EQUAL TEMPLATE_CPP_VERSION)
    return()
  endif()
  # A library and no program: some toolchains link nothing here, and a game's own flags are not set.
  set(CMAKE_TRY_COMPILE_TARGET_TYPE STATIC_LIBRARY)
  try_compile(_works "${CMAKE_BINARY_DIR}/cpp-version"
    SOURCES "${ROOT}/cmake/cpp_version_probe.cpp"
    CXX_STANDARD ${TEMPLATE_CPP_VERSION}
    OUTPUT_VARIABLE _output)
  set(_answer "${_works}")
  unset(_works CACHE) # it is asked again when the toolchain beside the compiler may be another
  if(NOT _answer)
    # The first of them, and no list of CMake's: a line of an error has semicolons.
    string(REGEX MATCH "[^\n]*error[^\n]*" _errors "${_output}")
    message(FATAL_ERROR "The compiler has not all of C++${TEMPLATE_CPP_VERSION} that is needed.\n"
      "  It is ${_this}. When its version is right, what does not go with it is the C++ library: "
      "Clang uses the newest GCC's on Linux and Visual Studio's on Windows.\n"
      "    ${_errors}\n${_what_to_do}")
  endif()
  set(RMP_CPP_VERSION_WORKS ${TEMPLATE_CPP_VERSION} CACHE INTERNAL "cmake/cpp_version.cmake asked it")
endfunction()
