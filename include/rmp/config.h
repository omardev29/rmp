#pragma once
// ---------------------------------------------------------------------------
// rmp/config.h — the values that come from rmp.toml.
//
//     InitWindow(RMP_WINDOW_WIDTH, RMP_WINDOW_HEIGHT, RMP_WINDOW_TITLE);
//
// They are macros rather than constants on purpose: a game in plain C, like
// examples/plain_c/, can use the same ones, and a C file has no namespaces to
// reach into.
//
// This header exists so that the word "generated" never appears in anyone's
// code. What it includes is rewritten by tools/configure.py on every configure
// and is not committed; this file is, so an editor that cannot find the other
// one still resolves the include.
//
// YOU DO NOT INCLUDE THIS, and that is deliberate. Every public rmp/ header
// includes it -- tools/header_check.sh fails the one that does not -- so
// whichever of them you were reaching for anyway, these values are already
// there.
//
// It is the single exception to the rule in rmp/app.h that our headers include
// none of our headers, and it earns it by measurement rather than by argument:
// one include, of the generated file that holds the #defines and includes
// nothing itself, 27 ms to parse against an empty file's 28. The rule is there
// to stop compile time and coupling from creeping in, and a leaf header below
// measurement noise does neither.
//
// The alternative would be making people remember an include whose only job is
// to hand them a number the .toml already decided: a tax with nothing on the
// other side of it, and one that is easy to pay twice without anything saying so.
//
// The one place you still write it yourself is plain C — see
// examples/plain_c/src/main.c — because a C file includes no rmp/ header at all.
// ---------------------------------------------------------------------------

// The framework's own library is built with RMP_CONFIG_PARTS, and then each file
// of it includes the part it reads (rmp/generated/size.h, ui.h...): a new title
// compiles one file again and not all of them. A game never defines it.
#ifndef RMP_CONFIG_PARTS
#include <rmp/generated/config.h>
#endif

// ---------------------------------------------------------------------------
// Lifetimes, told to the compiler.
//
// A reference, a view or a span that a function hands back points into
// something else, and is gone the moment that something is. These say what it
// points into, and a compiler that reads them warns where one is kept longer:
//
//     const rmp::ui::Panel &best = pick(make_panels()); // the panels died here
//
// They are attributes: the code that is generated is the same with them and
// without, and each one is empty where the compiler has nothing to read it with
// (gcc has none). A game writes them on its own functions the same way.
//
// Here and nowhere else is a compiler's own spelling written: the day one of
// them changes, or the standard has its own, this is the file that changes.
// ---------------------------------------------------------------------------
#ifdef __cplusplus

#if __has_cpp_attribute(clang::lifetimebound)
// What comes back points into this parameter; after a member function's
// parentheses, into the object it is called on. On a constructor's parameter,
// the object that is made does.
//
//     const Item &best(const Bag &bag RMP_LIFETIMEBOUND);
//     std::string_view name() const RMP_LIFETIMEBOUND;
#define RMP_LIFETIMEBOUND [[clang::lifetimebound]]
// The same, for a parameter that is itself a view and is taken by value --
// std::string_view, std::span, rmp::Ref. What comes back points at what the
// view does, not into the parameter: Clang knows, and MSVC, which would warn
// about correct code, is not told.
#define RMP_LIFETIMEBOUND_VIEW [[clang::lifetimebound]]
#elif __has_cpp_attribute(msvc::lifetimebound)
#define RMP_LIFETIMEBOUND [[msvc::lifetimebound]]
#define RMP_LIFETIMEBOUND_VIEW
#else
#define RMP_LIFETIMEBOUND
#define RMP_LIFETIMEBOUND_VIEW
#endif

// Clang 23 gave it a name of its own, and warns about the one it had.
#if __has_cpp_attribute(clang::lifetime_capture_by_this)
// The object this is called on keeps the parameter, which has to outlive it.
// Clang 24 is the first to warn; before, it says so to whoever reads it.
#define RMP_LIFETIME_CAPTURED [[clang::lifetime_capture_by_this]]
#elif __has_cpp_attribute(clang::lifetime_capture_by)
#define RMP_LIFETIME_CAPTURED [[clang::lifetime_capture_by(this)]]
#else
#define RMP_LIFETIME_CAPTURED
#endif

#if __has_cpp_attribute(gsl::Pointer)
// On a class that only points at what it was made from, as a view does:
// `class RMP_POINTER Ref`.
#define RMP_POINTER [[gsl::Pointer]]
#else
#define RMP_POINTER
#endif

#endif // __cplusplus
