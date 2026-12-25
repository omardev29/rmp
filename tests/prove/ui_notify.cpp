// The notices, a ring of the last few, whoever sends however many.
#include "prove.h"
#include "rmp/ui/notify.cpp"

using namespace rmp::ui;
using namespace rmp::ui::detail;

// Puts the interface in the frame loop, which is not here.
void rmp::ui::detail::join_loop() {}

// From every state the ring can be in, one after another.
// PROVES src/rmp/ui/notify.cpp: nth, enqueue
// WITH TEXT 1 ITEMS 1 UNWIND 12
// BREAKS src/rmp/ui/notify.cpp: `if (notices.count == detail::NOTICE_RING) {` -> `if (notices.count > detail::NOTICE_RING) {`
void prove_the_ring_holds_the_last_few() {
    for (int first = 0; first < NOTICE_RING; ++first) {
        for (int count = 0; count <= NOTICE_RING; ++count) {
            notices.first = first;
            notices.count = count;
            Notice n{};
            n.seconds = 7;
            enqueue(std::move(n));
            RMP_HOLDS(notices.count == (count < NOTICE_RING ? count + 1 : NOTICE_RING),
                      "as many as it has places");
            RMP_HOLDS(notices.first >= 0 && notices.first < NOTICE_RING,
                      "and the first is one of them");
            RMP_HOLDS(nth(notices.count - 1).seconds == 7,
                      "the last sent is the last there");
        }
    }
}

// PROVES src/rmp/ui/notify.cpp: alpha_of
// WITH TEXT 4 ITEMS 2 UNWIND 12
// BREAKS src/rmp/ui/notify.cpp: `return left > 0 ? left / fade : 0.0f;` -> `return left / fade;`
// IKOS intervals
// IKOS BREAKS src/rmp/ui/notify.cpp: `const float left = n.seconds - n.age;` -> `const float left = n.seconds - (&n + 1)->age;`
void prove_a_notice_fades_between_there_and_gone() {
    Notice n{};
    n.seconds = any<float>();
    n.age = any<float>();
    RMP_GIVEN(n.seconds > 0 && n.age >= 0 && std::isfinite(n.age));
    const float alpha = alpha_of(n);
    RMP_HOLDS(alpha >= 0 && alpha <= 1, "between none and whole");
}
