// ---------------------------------------------------------------------------
// rmp::container: what is not a template. How one that is full, or asked for
// what it has not, ends the program; and where a text is cut.
// ---------------------------------------------------------------------------

// PROVED BY IKOS, in the framework's tests/prove/ikos.txt: whole_letters

#include <rmp/container.h>

#include "../invariant.h"

#include <raylib.h>

#include <cstdlib>

namespace rmp::container::detail {

#if defined(RMP_PROVED_BY_ESBMC)
// A proof fails where a game would stop.
void stop_full(const std::size_t /*room*/) {
    RMP_INVARIANT(false, "nothing is put in a full one");
    std::abort();
}
void stop_outside(const std::size_t /*index*/, const std::size_t /*size*/) {
    RMP_INVARIANT(false, "nothing is asked for that is not there");
    std::abort();
}
#else
// RMP_COVERAGE_OFF(each ends the program: a test runs them in a child, whose counts die with it)
void stop_full(const std::size_t room) {
    TraceLog(
        LOG_ERROR,
        "RMP: one more was put in a rmp::container::FixedVector that holds %zu and is "
        "full. The program stops here, for past its end is somebody else's memory. Give "
        "it more room, or ask with try_push_back()",
        room);
    std::abort();
}

void stop_outside(const std::size_t index, const std::size_t size) {
    TraceLog(
        LOG_ERROR,
        "RMP: number %zu of a rmp::container::FixedVector that has %zu in it was asked "
        "for. The program stops here, for that is not one of them",
        index, size);
    std::abort();
}
// RMP_COVERAGE_ON
#endif

std::size_t whole_letters(const std::string_view text, const std::size_t room) {
    if (text.size() <= room) return text.size();
    // A letter is four bytes at most, so its first is three back at most; with none there this is
    // no UTF-8, and it is cut where the room ends.
    for (std::size_t back = 0; back < 4 && back <= room; ++back) {
        const auto byte = static_cast<unsigned char>(text[room - back]);
        if ((byte & 0xC0U) != 0x80U) return room - back;
    }
    return room;
}

} // namespace rmp::container::detail
