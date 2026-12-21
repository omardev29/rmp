# game.cmake -- the game's own CMake (Omar, 2026-12-20; at the project's root
# since 2026-12-21, beside rmp.toml, where it reads as the game's and not the
# framework's).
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
#   ${RMP_GAME_ROOT}              the game's folder (this file's own), the same
#                                 in every build
#
# iOS builds through an Xcode project tools/configure.py writes, which does not
# read this file: configure says so when this file has commands and iOS is
# enabled. And a download here happens on every machine that builds the game,
# its CI included: pin each one -- a tag, or better a release's archive and its
# URL_HASH -- so that every build gets the same bytes; a library copied under
# thirdparty/ builds with no network at all.
#
# Examples -- uncomment one, or copy its shape:
#
#   include(FetchContent)    # once, before the first FetchContent_*
#
# JSON, nlohmann/json: one header. The release's archive is the small one.
#
#   FetchContent_Declare(json
#     URL https://github.com/nlohmann/json/releases/download/v3.12.0/json.tar.xz
#     URL_HASH SHA256=<the sha256 of that file>)
#   FetchContent_MakeAvailable(json)
#   rmp_game_link(nlohmann_json::nlohmann_json)
#
# An ECS, EnTT (rmp::ecs works beside it; Flecs is [ecs] flecs = true instead):
#
#   FetchContent_Declare(entt GIT_REPOSITORY https://github.com/skypjack/entt
#                        GIT_TAG v3.14.0 GIT_SHALLOW TRUE)
#   FetchContent_MakeAvailable(entt)
#   rmp_game_link(EnTT::EnTT)
#
# Text formatting, fmt:
#
#   FetchContent_Declare(fmt GIT_REPOSITORY https://github.com/fmtlib/fmt
#                        GIT_TAG 11.1.4 GIT_SHALLOW TRUE)
#   FetchContent_MakeAvailable(fmt)
#   rmp_game_link(fmt::fmt)
#
# 2D physics, Box2D (its own tests and samples off):
#
#   set(BOX2D_UNIT_TESTS OFF CACHE BOOL "" FORCE)
#   set(BOX2D_SAMPLES OFF CACHE BOOL "" FORCE)
#   FetchContent_Declare(box2d GIT_REPOSITORY https://github.com/erincatto/box2d
#                        GIT_TAG v3.1.0 GIT_SHALLOW TRUE)
#   FetchContent_MakeAvailable(box2d)
#   rmp_game_link(box2d)
#
# A library of the machine's, found where it is installed:
#
#   find_package(SQLite3 REQUIRED)
#   rmp_game_link(SQLite::SQLite3)
#
# A library of the game's own, its sources in the game's folder:
#
#   add_library(pathing STATIC "${RMP_GAME_ROOT}/thirdparty/pathing/pathing.c")
#   rmp_game_link(pathing)
#
# A definition for the game's code alone:
#
#   target_compile_definitions(${RMP_GAME_TARGET} PRIVATE MY_GAME_CHEATS=1)
