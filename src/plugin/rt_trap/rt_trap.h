/* SPDX-License-Identifier: GPL-3.0-only */
#ifndef BOUNCE_RT_TRAP_H
#define BOUNCE_RT_TRAP_H

/* Real-time trap (B1.1). Linked into a test executable, it interposes the C library's
 * allocation, lock and I/O entry points (macOS dyld __interpose) and counts every call
 * made by the one thread that armed it. operator new/delete, std::mutex, std::string
 * growth, printf's dtoa buffers all end in these calls, so a block of audio-thread code
 * run while armed is real-time clean exactly when the counts stay 0.
 *
 * Not for the plugin itself: test executables only. */

#ifdef __cplusplus
extern "C" {
#endif

/* 1 where the trap works (macOS), 0 where this is a stub. */
int bounce_rt_trap_available(void);

/* Arm for the calling thread (one thread at a time) / disarm. */
void bounce_rt_trap_arm(void);
void bounce_rt_trap_disarm(void);

/* Calls caught while armed, by kind, since the last reset. */
long bounce_rt_trap_alloc_hits(void); /* malloc family, including free */
long bounce_rt_trap_lock_hits(void);  /* mutexes, rwlocks, unfair locks, condvars, semaphores */
long bounce_rt_trap_io_hits(void);    /* read, write, open, close */
void bounce_rt_trap_reset(void);

/* Name of the i-th caught call (i < 16), or 0. */
const char* bounce_rt_trap_caught(int i);

#ifdef __cplusplus
}
#endif

#endif
