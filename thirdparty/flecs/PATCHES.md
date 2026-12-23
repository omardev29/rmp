# This is a MODIFIED copy of Flecs 4.2.0

Upstream: <https://github.com/SanderMertens/flecs>, tag `v4.2.0`, commit
`6566d4b7bd`, the single-file distribution in `distr/`. MIT, `LICENSE` beside
this file. `flecs.c` and `flecs.h` are the released files with the changes
below (Omar, 2026-12-22): one in `flecs.h`, the rest in `flecs.c`. As released they
were sha256 `56aad77cf5f9c958425a1fc0a5e53ef03f32f9e93f81fcb7c41bc409c2615a60`
(`flecs.c`) and `5cb63ed919653774b50371128c6908560f90a7fdfb7ca3f7e0fe1e0e30f6a76f`
(`flecs.h`).

All of them but the last two are about systems on several threads (`set_threads()`,
`multi_threaded()`). Each site carries `PATCHED (rmp)`; re-apply them when
bumping, or drop them when Flecs has fixed what each one says, which
`tests/flecs_test.cpp` tells: it plays six worlds on two, four and seven
threads and holds each to the same world on one.

## A wait knows why it woke

| Line | Change | Why |
|---|---|---|
| 4132 | the world counts the times the workers were let go (`workers_round`), and says whether they are to quit (`workers_quit`), both under `sync_mutex` | the next two |
| 64286, 64312, 64334, 64430 | `flecs_wait_for_round()`: a worker waits until that count moves; `flecs_worker()` and `flecs_sync_worker()` wait through it and learn there whether to quit; the main thread, in `flecs_wait_for_sync()`, until every worker waits | each waited on a condition variable once, with no question asked on waking. POSIX and Windows both let a wait return with nobody having signalled: a worker then ran the frame's systems a second time, or while the main thread changed the world -- wrong results, a hang or a crash, each seen by waking them so on purpose |
| 64456, 64488, 64504 | `flecs_signal_workers()` moves the count, `flecs_join_worker_threads()` sets the other | the workers read `world->flags` to know whether to quit, with no lock, while the main thread wrote other bits of it: a data race, harmless in practice, that ThreadSanitizer reports |
| 64332, 64411 | a worker that has started signals, and the main thread sleeps in `flecs_wait_for_workers()` until all have | it asked in a loop, taking and giving back the lock, with nothing to make it let another thread run: a core spent for as long as the threads take to start, and under valgrind, which runs one thread at a time, a game that never went on |

## The main thread keeps the books of a query the workers walk

Every worker walks every table of a system's query and takes its share of each.
Each of them also did, at once and unguarded, what has to be done once a walk.

| Line | Change | Why |
|---|---|---|
| 63836, 63896, 63929 | `flecs_pipeline_on_workers()`: before the workers are let go, the main thread sorts the queries they are about to walk and marks them seen; after, it takes the mark back | each worker sorted a query with `order_by()` as it began to walk it: several threads moving the rows of one table. A `multi_threaded()` system with `order_by()` crashed on its first frames, in a release too |
| 2097, 77972, 77980 | `on_workers`, in a query's cache: walked under it, a query is not sorted again and `prev_match_count` is not written | the same, and every worker wrote one number into `prev_match_count`: a data race that ThreadSanitizer reports |
| 63536, 63570 | a sorted `multi_threaded()` system has a turn of its own in the pipeline, with every worker waited for before and after | it is sorted after what the systems before it wrote; and a sorted walk hands an entity to another worker than an unsorted one does, so the next system read what it was still writing |
| 2052, 76794, 78031, 85090, 85465 | on every thread but the main one, a system's iterator carries `EcsIterOtherWorker`, and does not mark the tables it wrote as changed nor synchronise the query's monitors | every worker did, for the same tables: races on the counters that change detection compares |

## Memory read before it is written

| Line | Change | Why |
|---|---|---|
| 92346 | a member added to a struct starts as zeros | its old size and offset were compared with the new ones before anything had written them. The answer is not used for a member that is new, so nothing came out wrong; valgrind's nightly run stopped at each read (issue #123), in a desktop's debug build, whose explorer describes components with it |

## An alignment, where a pointer has 32 bits

| Line | Change | Why |
|---|---|---|
| `flecs.h` 1200 | `ECS_ALIGNOF()` asks `offsetof()` for the place of a `T` after a `char`, in C on a 32-bit gcc or clang | it took the address of a member of a null pointer: undefined, and clang's UBSan stopped the 32-bit tests (`rmp test bits32`) in `flecs_bootstrap()`, before the first world was made. The number is the same |

## Not covered

As unsafe as in the released Flecs: a query with `order_by()`
walked by hand from inside a `multi_threaded()` system, which still sorts there
when it has to.
