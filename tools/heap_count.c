// ---------------------------------------------------------------------------
// heap_count.c -- how much of the heap a game uses, for `rmp run perf --verbose`.
//
// Not a part of any game: rmp compiles it on the spot with the machine's own C compiler
// and has the system's loader put it in front of malloc() for that one run (LD_PRELOAD;
// DYLD_INSERT_LIBRARIES on macOS). So a build counts nothing, weighs nothing more, and
// needs no profiler installed.
//
// What counts is what the GAME asks for: a call that comes from the program itself --
// the game, the framework, raylib and whatever else is linked into it -- or from the
// C++ library, which asks for the game. A graphics driver keeps tens of megabytes of its
// own, other ones on each machine, and none of it is the game's to lower.
//
// The framework reads the numbers through rmp_heap_count() (src/rmp/app/clock.cpp),
// found by its name while the game runs.
// ---------------------------------------------------------------------------

#if !defined(_GNU_SOURCE)
#define _GNU_SOURCE // NOLINT(bugprone-reserved-identifier): what glibc asks for RTLD_NEXT
#endif

#include <dlfcn.h>
#include <errno.h>
#include <sched.h>
#include <stdatomic.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include <sys/mman.h>

#if defined(__APPLE__)
#include <mach-o/dyld.h>
#include <mach-o/loader.h>
#include <stdlib.h>
#else
#include <link.h>
_Noreturn void abort(void); // all that is wanted of <stdlib.h>, which declares what is here
#endif

#if !defined(MAP_ANONYMOUS)
#define MAP_ANONYMOUS MAP_ANON
#endif

#define CALLER ((uintptr_t)__builtin_return_address(0))

// --- what is counted -------------------------------------------------------

// The game's blocks and their sizes: open addressing, in memory of its own, so that
// counting asks malloc() for nothing.
struct block {
    uintptr_t at; // 0: nobody
    size_t size;
};

static struct {
    atomic_flag lock;
    atomic_int off; // while the framework writes down what it counted
    struct block *table;
    size_t capacity; // a power of two
    size_t held;
    uint64_t allocations;
    uint64_t live;
    uint64_t most;
} heap = { .lock = ATOMIC_FLAG_INIT };

static void lock(void) {
    while (atomic_flag_test_and_set_explicit(&heap.lock, memory_order_acquire))
        sched_yield();
}

static void unlock(void) {
    atomic_flag_clear_explicit(&heap.lock, memory_order_release);
}

static size_t place_of(uintptr_t at) {
    return (size_t)((at >> 4) * 0x9E3779B97F4A7C15ULL) & (heap.capacity - 1);
}

static struct block *find(uintptr_t at) {
    size_t i = place_of(at);
    while (heap.table[i].at != 0 && heap.table[i].at != at) i = (i + 1) & (heap.capacity - 1);
    return &heap.table[i];
}

static int grow(void) {
    const size_t before = heap.capacity;
    struct block *old = heap.table;
    const size_t capacity = before == 0 ? 1 << 16 : before * 2;
    void *room = mmap(NULL, capacity * sizeof(struct block), PROT_READ | PROT_WRITE,
                      MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (room == MAP_FAILED) return 0;
    heap.table = room;
    heap.capacity = capacity;
    for (size_t i = 0; i < before; ++i) {
        if (old[i].at != 0) *find(old[i].at) = old[i];
    }
    if (old != NULL) munmap(old, before * sizeof(struct block));
    return 1;
}

static void forget(uintptr_t at) {
    if (heap.capacity == 0) return;
    struct block *gone = find(at);
    if (gone->at == 0) return;
    heap.live -= gone->size;
    --heap.held;
    // Whoever came after it and was pushed along takes its place.
    size_t hole = (size_t)(gone - heap.table);
    heap.table[hole].at = 0;
    for (size_t i = (hole + 1) & (heap.capacity - 1); heap.table[i].at != 0;
         i = (i + 1) & (heap.capacity - 1)) {
        const size_t wanted = place_of(heap.table[i].at);
        const int stays = hole <= i ? (hole < wanted && wanted <= i) : (hole < wanted || wanted <= i);
        if (stays) continue;
        heap.table[hole] = heap.table[i];
        heap.table[i].at = 0;
        hole = i;
    }
}

static int the_games(uintptr_t caller);

static void *came(void *block, size_t size, uintptr_t caller) {
    if (block == NULL || atomic_load(&heap.off) != 0 || !the_games(caller)) return block;
    lock();
    if (heap.held * 2 >= heap.capacity && !grow()) {
        unlock();
        return block;
    }
    // An address seen before was given back by a way nobody told us of.
    forget((uintptr_t)block);
    *find((uintptr_t)block) = (struct block){ (uintptr_t)block, size };
    ++heap.held;
    ++heap.allocations;
    heap.live += size;
    if (heap.live > heap.most) heap.most = heap.live;
    unlock();
    return block;
}

static void went(void *block) {
    if (block == NULL) return;
    lock();
    forget((uintptr_t)block);
    unlock();
}

// Whether what is asked for from here on counts, and what has so far: how many times
// the game asked, the bytes it holds, and the most it held at once.
__attribute__((visibility("default"))) void rmp_heap_count(int counting, uint64_t *numbers) {
    atomic_store(&heap.off, counting == 0);
    lock();
    numbers[0] = heap.allocations;
    numbers[1] = heap.live;
    numbers[2] = heap.most;
    unlock();
}

// --- whose call it is ------------------------------------------------------

#define MAX_RANGES 8
static struct {
    uintptr_t first, last;
} code[MAX_RANGES];
static int codes;

static void its_code(uintptr_t first, size_t size) {
    if (codes < MAX_RANGES && size > 0) {
        code[codes].first = first;
        code[codes++].last = first + size;
    }
}

static int the_games(uintptr_t caller) {
    for (int i = 0; i < codes; ++i) {
        if (caller >= code[i].first && caller < code[i].last) return 1;
    }
    return 0;
}

// The C++ library: what it asks for, a game's string or vector asked it for.
static int cpp_library(const char *name) {
    return name != NULL && (strstr(name, "libstdc++") != NULL || strstr(name, "libc++") != NULL);
}

#if defined(__APPLE__)

__attribute__((constructor)) static void start(void) {
    for (uint32_t i = 0; i < _dyld_image_count(); ++i) {
        const struct mach_header_64 *image =
            (const struct mach_header_64 *)_dyld_get_image_header(i);
        if (image->filetype != MH_EXECUTE && !cpp_library(_dyld_get_image_name(i))) continue;
        const struct load_command *at = (const struct load_command *)(image + 1);
        for (uint32_t c = 0; c < image->ncmds; ++c) {
            const struct segment_command_64 *segment = (const struct segment_command_64 *)at;
            if (at->cmd == LC_SEGMENT_64 && (segment->initprot & 4) != 0)
                its_code(segment->vmaddr + (uintptr_t)_dyld_get_image_vmaddr_slide(i),
                         segment->vmsize);
            at = (const struct load_command *)((const char *)at + at->cmdsize);
        }
    }
}

// A call from here is the system's own: dyld changes everybody's but this library's.
#define REAL(name) name
#define OURS(name) ours_##name

#else

static int an_object(struct dl_phdr_info *object, size_t size, void *seen) {
    (void)size;
    int *first = seen;
    // The program comes first, and its name is empty.
    if (*first || cpp_library(object->dlpi_name)) {
        for (int i = 0; i < object->dlpi_phnum; ++i) {
            const ElfW(Phdr) *part = &object->dlpi_phdr[i];
            if (part->p_type == PT_LOAD && (part->p_flags & PF_X) != 0)
                its_code(object->dlpi_addr + part->p_vaddr, part->p_memsz);
        }
    }
    *first = 0;
    return 0;
}

static struct {
    void *(*malloc)(size_t);
    void *(*calloc)(size_t, size_t);
    void *(*realloc)(void *, size_t);
    void (*free)(void *);
    int (*posix_memalign)(void **, size_t, size_t);
    void *(*aligned_alloc)(size_t, size_t);
} real;

// dlsym() may ask for memory itself, before there is a malloc() to give it: this does,
// and never takes it back.
static _Alignas(16) char early[64 * 1024];
static atomic_size_t early_used;

static void *early_block(size_t size) {
    const size_t at = atomic_fetch_add(&early_used, (size + 15) & ~(size_t)15);
    return size < sizeof early && at + size <= sizeof early ? early + at : NULL;
}

static int is_early(const void *block) {
    return (const char *)block >= early && (const char *)block < early + sizeof early;
}

static int ready(void) {
    static atomic_int looking;
    if (real.free != NULL) return 1;
    if (atomic_exchange(&looking, 1) != 0) return 0;
    *(void **)&real.malloc = dlsym(RTLD_NEXT, "malloc");
    *(void **)&real.calloc = dlsym(RTLD_NEXT, "calloc");
    *(void **)&real.realloc = dlsym(RTLD_NEXT, "realloc");
    *(void **)&real.posix_memalign = dlsym(RTLD_NEXT, "posix_memalign");
    *(void **)&real.aligned_alloc = dlsym(RTLD_NEXT, "aligned_alloc");
    *(void **)&real.free = dlsym(RTLD_NEXT, "free");
    return 1;
}

__attribute__((constructor)) static void start(void) {
    int first = 1;
    (void)ready();
    dl_iterate_phdr(an_object, &first);
}

#define REAL(name) real.name
#define OURS(name) name

#endif

// --- in front of malloc() --------------------------------------------------

#pragma GCC visibility push(default)

void *OURS(malloc)(size_t size) {
#if !defined(__APPLE__)
    if (!ready()) return early_block(size);
#endif
    return came(REAL(malloc)(size), size, CALLER);
}

void *OURS(calloc)(size_t count, size_t size) {
#if !defined(__APPLE__)
    if (!ready()) return size != 0 && count > SIZE_MAX / size ? NULL : early_block(count * size);
#endif
    return came(REAL(calloc)(count, size), count * size, CALLER);
}

void OURS(free)(void *block) {
#if !defined(__APPLE__)
    if (is_early(block) || !ready()) return;
#endif
    // Forgotten first: freed, another thread may be given the same address.
    went(block);
    REAL(free)(block);
}

void *OURS(realloc)(void *block, size_t size) {
#if !defined(__APPLE__)
    if (!ready()) return block == NULL ? early_block(size) : NULL;
    if (is_early(block)) {
        void *moved = REAL(malloc)(size);
        const size_t there = (size_t)(early + sizeof early - (char *)block);
        if (moved != NULL) memcpy(moved, block, size < there ? size : there);
        return moved;
    }
#endif
    went(block);
    return came(REAL(realloc)(block, size), size, CALLER);
}

int OURS(posix_memalign)(void **block, size_t alignment, size_t size) {
#if !defined(__APPLE__)
    if (!ready()) return ENOMEM;
#endif
    const int refused = REAL(posix_memalign)(block, alignment, size);
    if (refused == 0) (void)came(*block, size, CALLER);
    return refused;
}

void *OURS(aligned_alloc)(size_t alignment, size_t size) {
#if !defined(__APPLE__)
    if (!ready()) return NULL;
#endif
    return came(REAL(aligned_alloc)(alignment, size), size, CALLER);
}

// C++'s new, where the C++ library is not linked into the game: the caller is who wrote
// `new`, and not the library that would ask malloc() for it. It cannot throw from here:
// with no memory left, the run ends.
// NOLINTBEGIN(bugprone-reserved-identifier): C++'s own names, as the linker knows them
#if defined(__LP64__)

static void *made(void *block) {
    if (block == NULL) abort();
    return block;
}

static void *aligned(size_t size, size_t alignment) {
    void *block = NULL;
    // posix_memalign() refuses less than a pointer's, which new may ask for (LLVM does).
    if (alignment < sizeof(void *)) alignment = sizeof(void *);
    return REAL(posix_memalign)(&block, alignment, size) == 0 ? block : NULL;
}

void *OURS(_Znwm)(size_t size) {
    return made(came(REAL(malloc)(size == 0 ? 1 : size), size, CALLER));
}

void *OURS(_Znam)(size_t size) {
    return made(came(REAL(malloc)(size == 0 ? 1 : size), size, CALLER));
}

void *OURS(_ZnwmRKSt9nothrow_t)(size_t size, const void *nothrow) {
    (void)nothrow;
    return came(REAL(malloc)(size == 0 ? 1 : size), size, CALLER);
}

void *OURS(_ZnamRKSt9nothrow_t)(size_t size, const void *nothrow) {
    (void)nothrow;
    return came(REAL(malloc)(size == 0 ? 1 : size), size, CALLER);
}

void *OURS(_ZnwmSt11align_val_t)(size_t size, size_t alignment) {
    return made(came(aligned(size, alignment), size, CALLER));
}

void *OURS(_ZnamSt11align_val_t)(size_t size, size_t alignment) {
    return made(came(aligned(size, alignment), size, CALLER));
}

#endif
// NOLINTEND(bugprone-reserved-identifier)

#pragma GCC visibility pop

#if defined(__APPLE__)

extern void *_Znwm(size_t) __asm("__Znwm");
extern void *_Znam(size_t) __asm("__Znam");
extern void *_ZnwmRKSt9nothrow_t(size_t, const void *) __asm("__ZnwmRKSt9nothrow_t");
extern void *_ZnamRKSt9nothrow_t(size_t, const void *) __asm("__ZnamRKSt9nothrow_t");
extern void *_ZnwmSt11align_val_t(size_t, size_t) __asm("__ZnwmSt11align_val_t");
extern void *_ZnamSt11align_val_t(size_t, size_t) __asm("__ZnamSt11align_val_t");

#define IN_FRONT_OF(name) { (const void *)OURS(name), (const void *)name }
__attribute__((used, section("__DATA,__interpose"))) static const struct {
    const void *ours;
    const void *theirs;
} in_front[] = {
    IN_FRONT_OF(malloc),
    IN_FRONT_OF(calloc),
    IN_FRONT_OF(realloc),
    IN_FRONT_OF(free),
    IN_FRONT_OF(posix_memalign),
    IN_FRONT_OF(aligned_alloc),
    IN_FRONT_OF(_Znwm),
    IN_FRONT_OF(_Znam),
    IN_FRONT_OF(_ZnwmRKSt9nothrow_t),
    IN_FRONT_OF(_ZnamRKSt9nothrow_t),
    IN_FRONT_OF(_ZnwmSt11align_val_t),
    IN_FRONT_OF(_ZnamSt11align_val_t),
};

#endif
