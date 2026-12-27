# SDL3, raylib's windowing backend when [linux], [windows] or [macos] backend is
# "sdl". It is not in the repository: it is downloaded once, as SDL releases it,
# checked against its sha256 and kept in build/downloads/. A game on another
# backend never comes here.
#
# What it is for is gamepads: SDL has drivers of its own for PlayStation, Xbox,
# Switch, Steam and others, and makes them rumble. raylib uses its window, its
# OpenGL context and its events, and nothing else, so everything else is off:
# the sound is miniaudio's, and the pictures and the drawing raylib's.
#
# The version is one, here and in thirdparty/FROZEN_VERSIONS.md: a new one is a
# new sha256 and a run of the canary, which builds and starts a game on it in
# Linux, Windows and macOS.
#
# A machine with no network: put the release's .tar.gz in build/downloads/, or
# unpack it and say where with -DFETCHCONTENT_SOURCE_DIR_SDL3=<folder>.

set(RMP_SDL3_VERSION 3.4.22)
set(RMP_SDL3_SHA256 60311d7eb782ba4db8dcf29c01c25e04071973a464a31dd96016dcdbe3ec9427)

# The release's .tar.gz, in build/downloads/: every folder of build/ takes it from
# there, and it is the network's once. Its sha256 is asked for each time.
function(_rmp_sdl3_archive out)
  set(_name "SDL3-${RMP_SDL3_VERSION}.tar.gz")
  set(_file "${CMAKE_CURRENT_SOURCE_DIR}/build/downloads/${_name}")
  set(_url "https://github.com/libsdl-org/SDL/releases/download/release-${RMP_SDL3_VERSION}/${_name}")
  if(NOT EXISTS "${_file}")
    message(STATUS "Downloading ${_url}")
    file(DOWNLOAD "${_url}" "${_file}.part" STATUS _status INACTIVITY_TIMEOUT 30)
    list(GET _status 0 _code)
    if(NOT _code EQUAL 0)
      list(GET _status 1 _why)
      file(REMOVE "${_file}.part")
      message(FATAL_ERROR
        "backend = \"sdl\" needs SDL ${RMP_SDL3_VERSION}, and it could not be downloaded: ${_why}\n"
        "  ${_url}\n"
        "With no network here, put that file in build/downloads/ and configure again. Or set the "
        "backend to \"glfw\", which downloads nothing.")
    endif()
    file(RENAME "${_file}.part" "${_file}")
  endif()
  file(SHA256 "${_file}" _sha256)
  if(NOT _sha256 STREQUAL RMP_SDL3_SHA256)
    message(FATAL_ERROR
      "${_file} is not SDL ${RMP_SDL3_VERSION} as it was released, and is not used.\n"
      "  its sha256 is ${_sha256}\n  and SDL's is  ${RMP_SDL3_SHA256}\n"
      "Delete it and configure again.")
  endif()
  set(${out} "${_file}" PARENT_SCOPE)
endfunction()

function(rmp_add_sdl3)
  # Options, as SDL's own CMake reads them: normal variables win over its
  # option()s (CMP0077), and none of them lands in the cache of the game.
  set(CMAKE_POLICY_DEFAULT_CMP0077 NEW)
  set(CMAKE_POLICY_DEFAULT_CMP0126 NEW)
  set(BUILD_SHARED_LIBS OFF)
  # The release is a PIE (RMP_RELEASE_PIE), and everything in it can be loaded
  # anywhere. Not every compiler does it unasked: zig for musl does not.
  set(CMAKE_POSITION_INDEPENDENT_CODE ON)
  set(SDL_SHARED OFF)
  set(SDL_STATIC ON)
  foreach(_part AUDIO GPU RENDER CAMERA HAPTIC SENSOR POWER DIALOG TRAY VULKAN OPENVR KMSDRM OFFSCREEN DUMMYVIDEO
                TEST_LIBRARY TESTS EXAMPLES INSTALL FRIBIDI LIBTHAI LIBURING X11_XTEST X11_XSCRNSAVER)
    set(SDL_${_part} OFF)
  endforeach()
  # [linux] protocol, as cmake/linux_protocols.cmake found it on this machine.
  if(RMP_LINUX_PROTOCOLS_BUILT)
    foreach(_protocol x11 wayland)
      string(TOUPPER ${_protocol} _name)
      if(_protocol IN_LIST RMP_LINUX_PROTOCOLS_BUILT)
        set(SDL_${_name} ON)
      else()
        set(SDL_${_name} OFF)
      endif()
    endforeach()
  endif()

  include(FetchContent)
  set(_archive "")
  if(NOT FETCHCONTENT_SOURCE_DIR_SDL3)
    _rmp_sdl3_archive(_archive)
  endif()
  FetchContent_Declare(SDL3 URL "${_archive}" URL_HASH SHA256=${RMP_SDL3_SHA256} EXCLUDE_FROM_ALL SYSTEM)
  FetchContent_MakeAvailable(SDL3)

  # SDL keeps a table of every function it has, so that a player can put a newer
  # SDL in the place of the one inside a game. The table names them all, and
  # then nothing that is not used can be left out: 1.7 MB of a release. There is
  # no option for it, and this is the one of the cases SDL leaves it out for
  # that has no other effect on a build. SDL's code is as it was released.
  target_compile_definitions(SDL3-static PRIVATE SDL_THREAD_SAFETY_ANALYSIS)
  if(PRODUCTION_BUILD)
    if(MSVC)
      target_compile_options(SDL3-static PRIVATE /O1 /Gy /Gw)
    else()
      target_compile_options(SDL3-static PRIVATE -Os -ffunction-sections -fdata-sections -fvisibility=hidden)
    endif()
  endif()
endfunction()
