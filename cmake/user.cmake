# cmake/user.cmake -- the game's own CMake (Omar, 2026-12-20).
#
# rmp.toml makes the rest of the build, and this file is yours: `rmp new` gives
# it to the game with nothing but these comments, and the framework never
# writes it again. It is read at the end of the game's build -- the desktop,
# the web and the BSDs, and the Android build -- after the game's target
# exists, so whatever CMake does can be done here: a dependency through
# FetchContent or find_package, a library of the game's own, a definition.
#
#   rmp_game_link(<library>...)   links the game, its tests (game_test) and,
#                                 on Android, the game's library
#   ${RMP_GAME_TARGET}            the game's target, for anything else
#   ${RMP_GAME_ROOT}              the game's folder (this file's parent's
#                                 parent), the same in every build
#
# iOS builds through an Xcode project tools/configure.py writes, which does not
# read this file: configure says so when this file has commands and iOS is
# enabled. And a download here happens on every machine that builds the game,
# its CI included; a library copied under thirdparty/ builds with no network.
#
# Examples:
#
#   include(FetchContent)
#   FetchContent_Declare(entt GIT_REPOSITORY https://github.com/skypjack/entt
#                        GIT_TAG v3.14.0)
#   FetchContent_MakeAvailable(entt)
#   rmp_game_link(EnTT::EnTT)
#
#   find_package(SQLite3 REQUIRED)
#   rmp_game_link(SQLite::SQLite3)
#
#   add_library(pathing STATIC "${RMP_GAME_ROOT}/thirdparty/pathing/pathing.c")
#   rmp_game_link(pathing)
#
#   target_compile_definitions(${RMP_GAME_TARGET} PRIVATE MY_GAME_CHEATS=1)
