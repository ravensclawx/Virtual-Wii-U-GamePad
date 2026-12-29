#pragma once
#if defined(__APPLE__)
#include <dispatch/dispatch.h>
#include <libkern/OSCacheControl.h>
#include <mach/mach_time.h>
#include <os/lock.h>
#include <pthread.h>
#else
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <pthread.h>
#include <semaphore.h>
#include <time.h>
#ifndef MAP_JIT
#define MAP_JIT 0
#endif
using os_unfair_lock = pthread_mutex_t;
#define OS_UNFAIR_LOCK_INIT PTHREAD_MUTEX_INITIALIZER
static inline void os_unfair_lock_lock(os_unfair_lock* l) { pthread_mutex_lock(l); }
static inline bool os_unfair_lock_trylock(os_unfair_lock* l) { return pthread_mutex_trylock(l) == 0; }
static inline void os_unfair_lock_unlock(os_unfair_lock* l) { pthread_mutex_unlock(l); }
using dispatch_semaphore_t = sem_t*;
#define DISPATCH_TIME_FOREVER 0
static inline dispatch_semaphore_t dispatch_semaphore_create(long value) {
    auto* s = new sem_t;
    sem_init(s, 0, static_cast<unsigned int>(value));
    return s;
}
static inline long dispatch_semaphore_wait(dispatch_semaphore_t s, int) {
    while (sem_wait(s) == -1 && errno == EINTR) {}
    return 0;
}
static inline long dispatch_semaphore_signal(dispatch_semaphore_t s) {
    return sem_post(s);
}
#define QOS_CLASS_USER_INTERACTIVE 0
static inline int pthread_set_qos_class_self_np(int, int) { return 0; }
static inline void pthread_jit_write_protect_np(int) {}
static inline void sys_icache_invalidate(void* addr, size_t len) {
    char* start = static_cast<char*>(addr);
    __builtin___clear_cache(start, start + len);
}
struct mach_timebase_info_data_t {
    uint32_t numer;
    uint32_t denom;
};
static inline void mach_timebase_info(mach_timebase_info_data_t* info) {
    uint64_t freq = 0;
    __asm__ volatile("mrs %0, cntfrq_el0" : "=r"(freq));
    if (freq == 0) { info->numer = 1; info->denom = 1; return; }
    uint64_t a = 1000000000ull, b = freq;
    while (b) { uint64_t t = a % b; a = b; b = t; }
    info->numer = static_cast<uint32_t>(1000000000ull / a);
    info->denom = static_cast<uint32_t>(freq / a);
}
static inline uint64_t mach_absolute_time() {
    uint64_t cnt = 0;
    __asm__ volatile("mrs %0, cntvct_el0" : "=r"(cnt));
    return cnt;
}
#endif
