// ---------------------------------------------------------------------------
// report_once: the one place a "say it once" diagnostic lives.
//
// Four modules had grown their own flag for this (input's list of warned
// names, the sprite's `warned` bit, the UI arena's, the UI font's), and three
// more warned every frame because nobody had added a fifth. A table keyed by
// call site is what all of them wanted.
// ---------------------------------------------------------------------------

#include "../internal.h"

#include <rmp/object.h> // rmp::Callback, for the sink

#include <raylib.h>

#include <algorithm>
#include <array>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace rmp::detail {

namespace {

struct Seen {
    const void *site;
    std::string key; // empty for the unkeyed form
};

// Linear, and that is fine: it holds distinct mistakes, and a game with more
// than a handful of distinct mistakes has a bigger problem than this lookup.
void abort_on_report() { std::abort(); }

// The mistakes said so far, and what [dev] strict does with the first one.
// The dot at every use says "file state".
struct {
    std::vector<Seen> seen;
    bool strict = false;
    StrictHandler on_strict = abort_on_report;
} reports;

// Who else hears a report (set_report_sink). Behind a function, so it is
// built on first use: rmp::Callback is not a literal type, and a namespace-
// scope one would be initialised in an order nobody chose -- a report from
// another file's static initializer could find it unbuilt.
rmp::Callback<std::string_view> &sink() {
    static rmp::Callback<std::string_view> on_report;
    return on_report;
}

bool already(const void *site, std::string_view key) {
    return std::ranges::any_of(
        reports.seen, [&](const Seen &s) { return s.site == site && s.key == key; });
}

RMP_PRINTF_FORMAT(3, 0)
void emit(const void *site, std::string_view key, const char *fmt, va_list args) {
    if (already(site, key)) return;
    reports.seen.push_back(Seen{ site, std::string(key) });

    std::array<char, 1024> line{};
    std::vsnprintf(line.data(), line.size(), fmt, args);
    TraceLog(reports.strict ? LOG_ERROR : LOG_WARNING, "%s", line.data());
    // Before strict stops the program: the sink hears every line, the fatal
    // one included.
    sink()(std::string_view(line.data()));
    if (reports.strict) {
        TraceLog(LOG_ERROR,
                 "[dev] strict = true: the diagnostic above is fatal in a debug build. "
                 "Fix it, or set strict = false in rmp.toml.");
        reports.on_strict();
    }
}

} // namespace

// C-style variadic on purpose: this is printf into TraceLog, which is one
// itself, and the callers hand over raylib ints and C strings. A parameter
// pack here would only be a longer way to reach vsnprintf.
// NOLINTNEXTLINE(modernize-avoid-variadic-functions)
void report_once(const void *site, const char *fmt, ...) {
    va_list args;
    va_start(args, fmt);
    emit(site, "", fmt, args);
    va_end(args);
}

// NOLINTNEXTLINE(modernize-avoid-variadic-functions)
void report_once_keyed(const void *site, const char *key, const char *fmt, ...) {
    va_list args;
    va_start(args, fmt);
    emit(site, key != nullptr ? std::string_view(key) : std::string_view(), fmt, args);
    va_end(args);
}

// NOLINTNEXTLINE(modernize-avoid-variadic-functions)
void report_once_keyed(const void *site, std::string_view key, const char *fmt, ...) {
    va_list args;
    va_start(args, fmt);
    emit(site, key, fmt, args);
    va_end(args);
}

// --- invariant.h -----------------------------------------------------------

namespace {
// RMP_COVERAGE_OFF(it ends the program)
void abort_on_broken() { std::abort(); }
// RMP_COVERAGE_ON
struct {
    InvariantHandler on_broken = abort_on_broken;
} invariants;
} // namespace

InvariantHandler set_invariant_handler(InvariantHandler handler) {
    const InvariantHandler previous = invariants.on_broken;
    invariants.on_broken = handler != nullptr ? handler : abort_on_broken;
    return previous;
}

// NOLINTNEXTLINE(custom-rmp-raw-pointer): __FILE__ and a literal
void invariant_failed(const char *file, const int line, const char *promise) {
    TraceLog(LOG_ERROR,
             "RMP: a bug of the framework's, not of your game: %s:%d broke the promise "
             "\"%s\". The program stops here, where a debugger sees why. Please report "
             "it: https://github.com/omardev29/rmp/issues",
             file, line, promise);
    invariants.on_broken();
}

void set_strict(bool on) { reports.strict = on; }
bool strict() { return reports.strict; }

StrictHandler set_strict_handler(StrictHandler handler) {
    StrictHandler previous = reports.on_strict;
    reports.on_strict = handler != nullptr ? handler : abort_on_report;
    return previous;
}

void set_report_sink(rmp::Callback<std::string_view> on_report) {
    sink() = std::move(on_report);
}

// What the app's frame does for rmp::lang (internal.h), once the text module
// has said what. Here, in the library, because app.cpp is compiled into each
// executable; behind a function, like the sink.
// WARNING: see src/rmp/CLAUDE.md, "The UI and the texts join the frame only when
// used".
struct TextHooks {
    rmp::Callback<> begin_frame;
    rmp::Callback<> end;
};
TextHooks &text_hooks() {
    static TextHooks hooks;
    return hooks;
}

void set_text_hooks(rmp::Callback<> begin_frame, rmp::Callback<> end) {
    text_hooks().begin_frame = std::move(begin_frame);
    text_hooks().end = std::move(end);
}
void text_begin_frame() { text_hooks().begin_frame(); }
void text_end() { text_hooks().end(); }

int report_count() { return static_cast<int>(reports.seen.size()); }
void reset_reports_for_tests() { reports.seen.clear(); }

} // namespace rmp::detail
