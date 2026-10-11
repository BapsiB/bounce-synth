/* SPDX-License-Identifier: GPL-3.0-only */
/* Real-time trap (B1.1): see rt_trap.h.
 *
 * On macOS every image loaded at launch that carries a __DATA,__interpose section has
 * its {replacement, original} pairs applied by dyld to all other images, so the
 * executable, libc++ and the system libraries all reach the wrappers below. Inside this
 * dylib the names still bind to the originals, which is how the wrappers forward.
 *
 * The wrappers themselves must not allocate: they use one atomic load and pthread_self()
 * to test "armed for this thread", and static storage to record what they caught. */

#include "rt_trap.h"

#if defined(__APPLE__)

#include <dispatch/dispatch.h>
#include <fcntl.h>
#include <mach/mach.h>
#include <malloc/malloc.h>
#include <os/lock.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdlib.h>
#include <unistd.h>

static _Atomic(uintptr_t) g_armed_thread = 0;
static _Atomic long g_alloc_hits = 0;
static _Atomic long g_lock_hits = 0;
static _Atomic long g_io_hits = 0;
#define CAUGHT_MAX 16
static const char* _Atomic g_caught[CAUGHT_MAX];
static _Atomic int g_caught_count = 0;

static inline int armed(void) {
  const uintptr_t t = atomic_load_explicit(&g_armed_thread, memory_order_relaxed);
  return t != 0 && t == (uintptr_t)pthread_self();
}

static void record(_Atomic long* counter, const char* name) {
  atomic_fetch_add_explicit(counter, 1, memory_order_relaxed);
  const int i = atomic_fetch_add_explicit(&g_caught_count, 1, memory_order_relaxed);
  if (i < CAUGHT_MAX) {
    atomic_store_explicit(&g_caught[i], name, memory_order_relaxed);
  }
}

#define TRAP_ALLOC(name) \
  if (armed()) record(&g_alloc_hits, name)
#define TRAP_LOCK(name) \
  if (armed()) record(&g_lock_hits, name)
#define TRAP_IO(name) \
  if (armed()) record(&g_io_hits, name)

int bounce_rt_trap_available(void) { return 1; }

void bounce_rt_trap_arm(void) {
  atomic_store_explicit(&g_armed_thread, (uintptr_t)pthread_self(), memory_order_seq_cst);
}

void bounce_rt_trap_disarm(void) {
  atomic_store_explicit(&g_armed_thread, (uintptr_t)0, memory_order_seq_cst);
}

long bounce_rt_trap_alloc_hits(void) { return atomic_load(&g_alloc_hits); }
long bounce_rt_trap_lock_hits(void) { return atomic_load(&g_lock_hits); }
long bounce_rt_trap_io_hits(void) { return atomic_load(&g_io_hits); }

void bounce_rt_trap_reset(void) {
  atomic_store(&g_alloc_hits, 0);
  atomic_store(&g_lock_hits, 0);
  atomic_store(&g_io_hits, 0);
  atomic_store(&g_caught_count, 0);
  for (int i = 0; i < CAUGHT_MAX; ++i) {
    atomic_store(&g_caught[i], (const char*)0);
  }
}

const char* bounce_rt_trap_caught(int i) {
  if (i < 0 || i >= CAUGHT_MAX) {
    return 0;
  }
  return atomic_load(&g_caught[i]);
}

/* --- allocation --- */
static void* trap_malloc(size_t n) {
  TRAP_ALLOC("malloc");
  return malloc(n);
}
static void* trap_calloc(size_t c, size_t n) {
  TRAP_ALLOC("calloc");
  return calloc(c, n);
}
static void* trap_realloc(void* p, size_t n) {
  TRAP_ALLOC("realloc");
  return realloc(p, n);
}
static void* trap_reallocf(void* p, size_t n) {
  TRAP_ALLOC("reallocf");
  return reallocf(p, n);
}
static void* trap_valloc(size_t n) {
  TRAP_ALLOC("valloc");
  return valloc(n);
}
static void* trap_aligned_alloc(size_t a, size_t n) {
  TRAP_ALLOC("aligned_alloc");
  return aligned_alloc(a, n);
}
static int trap_posix_memalign(void** p, size_t a, size_t n) {
  TRAP_ALLOC("posix_memalign");
  return posix_memalign(p, a, n);
}
static void trap_free(void* p) {
  if (p) {
    TRAP_ALLOC("free");
  }
  free(p);
}
static void* trap_malloc_zone_malloc(malloc_zone_t* z, size_t n) {
  TRAP_ALLOC("malloc_zone_malloc");
  return malloc_zone_malloc(z, n);
}
static void* trap_malloc_zone_calloc(malloc_zone_t* z, size_t c, size_t n) {
  TRAP_ALLOC("malloc_zone_calloc");
  return malloc_zone_calloc(z, c, n);
}
static void* trap_malloc_zone_realloc(malloc_zone_t* z, void* p, size_t n) {
  TRAP_ALLOC("malloc_zone_realloc");
  return malloc_zone_realloc(z, p, n);
}
static void* trap_malloc_zone_memalign(malloc_zone_t* z, size_t a, size_t n) {
  TRAP_ALLOC("malloc_zone_memalign");
  return malloc_zone_memalign(z, a, n);
}
static void trap_malloc_zone_free(malloc_zone_t* z, void* p) {
  TRAP_ALLOC("malloc_zone_free");
  malloc_zone_free(z, p);
}

/* --- locks and blocking waits --- */
static int trap_pthread_mutex_lock(pthread_mutex_t* m) {
  TRAP_LOCK("pthread_mutex_lock");
  return pthread_mutex_lock(m);
}
static int trap_pthread_mutex_trylock(pthread_mutex_t* m) {
  TRAP_LOCK("pthread_mutex_trylock");
  return pthread_mutex_trylock(m);
}
static int trap_pthread_rwlock_rdlock(pthread_rwlock_t* l) {
  TRAP_LOCK("pthread_rwlock_rdlock");
  return pthread_rwlock_rdlock(l);
}
static int trap_pthread_rwlock_wrlock(pthread_rwlock_t* l) {
  TRAP_LOCK("pthread_rwlock_wrlock");
  return pthread_rwlock_wrlock(l);
}
static int trap_pthread_rwlock_tryrdlock(pthread_rwlock_t* l) {
  TRAP_LOCK("pthread_rwlock_tryrdlock");
  return pthread_rwlock_tryrdlock(l);
}
static int trap_pthread_rwlock_trywrlock(pthread_rwlock_t* l) {
  TRAP_LOCK("pthread_rwlock_trywrlock");
  return pthread_rwlock_trywrlock(l);
}
static int trap_pthread_cond_wait(pthread_cond_t* c, pthread_mutex_t* m) {
  TRAP_LOCK("pthread_cond_wait");
  return pthread_cond_wait(c, m);
}
static int trap_pthread_cond_timedwait(pthread_cond_t* c, pthread_mutex_t* m,
                                       const struct timespec* t) {
  TRAP_LOCK("pthread_cond_timedwait");
  return pthread_cond_timedwait(c, m, t);
}
static void trap_os_unfair_lock_lock(os_unfair_lock_t l) {
  TRAP_LOCK("os_unfair_lock_lock");
  os_unfair_lock_lock(l);
}
static bool trap_os_unfair_lock_trylock(os_unfair_lock_t l) {
  TRAP_LOCK("os_unfair_lock_trylock");
  return os_unfair_lock_trylock(l);
}
static intptr_t trap_dispatch_semaphore_wait(dispatch_semaphore_t s, dispatch_time_t t) {
  TRAP_LOCK("dispatch_semaphore_wait");
  return dispatch_semaphore_wait(s, t);
}
static kern_return_t trap_semaphore_wait(semaphore_t s) {
  TRAP_LOCK("semaphore_wait");
  return semaphore_wait(s);
}

/* --- I/O --- */
static ssize_t trap_write(int fd, const void* b, size_t n) {
  TRAP_IO("write");
  return write(fd, b, n);
}
static ssize_t trap_read(int fd, void* b, size_t n) {
  TRAP_IO("read");
  return read(fd, b, n);
}
static int trap_close(int fd) {
  TRAP_IO("close");
  return close(fd);
}
static int trap_open(const char* path, int flags, ...) {
  TRAP_IO("open");
  int mode = 0;
  if (flags & O_CREAT) {
    va_list ap;
    va_start(ap, flags);
    mode = va_arg(ap, int);
    va_end(ap);
  }
  return open(path, flags, mode);
}

typedef struct {
  const void* replacement;
  const void* original;
} interpose_t;

#define INTERPOSE(fn) {(const void*)(uintptr_t)&trap_##fn, (const void*)(uintptr_t)&fn}

__attribute__((used)) static const interpose_t g_interposers[]
    __attribute__((section("__DATA,__interpose"))) = {
        INTERPOSE(malloc),
        INTERPOSE(calloc),
        INTERPOSE(realloc),
        INTERPOSE(reallocf),
        INTERPOSE(valloc),
        INTERPOSE(aligned_alloc),
        INTERPOSE(posix_memalign),
        INTERPOSE(free),
        INTERPOSE(malloc_zone_malloc),
        INTERPOSE(malloc_zone_calloc),
        INTERPOSE(malloc_zone_realloc),
        INTERPOSE(malloc_zone_memalign),
        INTERPOSE(malloc_zone_free),
        INTERPOSE(pthread_mutex_lock),
        INTERPOSE(pthread_mutex_trylock),
        INTERPOSE(pthread_rwlock_rdlock),
        INTERPOSE(pthread_rwlock_wrlock),
        INTERPOSE(pthread_rwlock_tryrdlock),
        INTERPOSE(pthread_rwlock_trywrlock),
        INTERPOSE(pthread_cond_wait),
        INTERPOSE(pthread_cond_timedwait),
        INTERPOSE(os_unfair_lock_lock),
        INTERPOSE(os_unfair_lock_trylock),
        INTERPOSE(dispatch_semaphore_wait),
        INTERPOSE(semaphore_wait),
        INTERPOSE(write),
        INTERPOSE(read),
        INTERPOSE(close),
        INTERPOSE(open),
};

#else /* !__APPLE__ : stub */

int bounce_rt_trap_available(void) { return 0; }
void bounce_rt_trap_arm(void) {}
void bounce_rt_trap_disarm(void) {}
long bounce_rt_trap_alloc_hits(void) { return 0; }
long bounce_rt_trap_lock_hits(void) { return 0; }
long bounce_rt_trap_io_hits(void) { return 0; }
void bounce_rt_trap_reset(void) {}
const char* bounce_rt_trap_caught(int i) { (void)i; return 0; }

#endif
