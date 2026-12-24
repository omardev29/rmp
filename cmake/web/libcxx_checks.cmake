# The bounds checks of Emscripten's C++ library, in a release.
#
# Emscripten's libc++ writes its mode, none, in a header of its own, over
# any -D and without a word. That header again with the mode in it, in a
# folder looked in first -- and asked whether it was the one read.
# The caller, CMakeLists.txt, takes the flags when RMP_WEB_LIBCXX_CHECKS is true.
set(_rmp_site "${CMAKE_CURRENT_BINARY_DIR}/rmp-libcxx")
if(EXISTS "${EMSCRIPTEN_SYSROOT}/include/c++/v1/__config_site")
  file(READ "${EMSCRIPTEN_SYSROOT}/include/c++/v1/__config_site" _rmp_text)
  string(REGEX REPLACE "#define _LIBCPP_HARDENING_MODE[^\n]*\n" "" _rmp_text "${_rmp_text}")
  file(WRITE "${_rmp_site}/__config_site"
       "${_rmp_text}\n#define _LIBCPP_HARDENING_MODE _LIBCPP_HARDENING_MODE_FAST\n")
endif()
include(CheckCXXSourceCompiles)
unset(RMP_WEB_LIBCXX_CHECKS CACHE)
set(CMAKE_REQUIRED_FLAGS "-I${_rmp_site}")
check_cxx_source_compiles("#include <vector>
  #if _LIBCPP_HARDENING_MODE != _LIBCPP_HARDENING_MODE_FAST
  #error not checked
  #endif
  int main() { return 0; }" RMP_WEB_LIBCXX_CHECKS)
unset(CMAKE_REQUIRED_FLAGS)
set(RMP_WEB_LIBCXX_FLAGS "-I${_rmp_site}")
