/*
 * haku-based-mac 跨平台原语兼容层：封装 Linux/Android 与 macOS (Darwin) 之间的
 * 线程同步、单调时钟睡眠、线程标识及匿名共享内存等系统差异。
 */
#ifndef NATIVE_COMPAT_PLATFORM_H
#define NATIVE_COMPAT_PLATFORM_H

#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#ifdef __APPLE__
#include <mach/mach_time.h>
#else
#include <sys/syscall.h>
#endif

#ifndef MAP_NORESERVE
#define MAP_NORESERVE 0
#endif

#ifdef __cplusplus
extern "C" {
#endif

/* 初始化条件变量：Linux 使用 CLOCK_MONOTONIC，macOS 默认结合相对等待使用 */
static inline void nc_cond_init_monotonic(pthread_cond_t *cv)
{
#ifdef __APPLE__
    pthread_cond_init(cv, NULL);
#else
    pthread_condattr_t attr;
    pthread_condattr_init(&attr);
    pthread_condattr_setclock(&attr, CLOCK_MONOTONIC);
    pthread_cond_init(cv, &attr);
    pthread_condattr_destroy(&attr);
#endif
}

/* 基于单调时钟绝对截止时间的条件变量等待，超时返回 ETIMEDOUT */
static inline int nc_cond_timedwait_mono(pthread_cond_t *cv, pthread_mutex_t *mu,
                                         const struct timespec *abs_mono)
{
#ifdef __APPLE__
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    time_t sec = abs_mono->tv_sec - now.tv_sec;
    long nsec = abs_mono->tv_nsec - now.tv_nsec;
    if (nsec < 0) {
        sec--;
        nsec += 1000000000L;
    }
    if (sec < 0 || (sec == 0 && nsec <= 0)) {
        return ETIMEDOUT;
    }
    struct timespec rel = { sec, nsec };
    return pthread_cond_timedwait_relative_np(cv, mu, &rel);
#else
    return pthread_cond_timedwait(cv, mu, abs_mono);
#endif
}

/* 基于相对纳秒数的条件变量等待，超时返回 ETIMEDOUT */
static inline int nc_cond_timedwait_rel_ns(pthread_cond_t *cv, pthread_mutex_t *mu, uint64_t rel_ns)
{
#ifdef __APPLE__
    struct timespec rel = {
        (time_t)(rel_ns / 1000000000ull),
        (long)(rel_ns % 1000000000ull)
    };
    return pthread_cond_timedwait_relative_np(cv, mu, &rel);
#else
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    uint64_t total = (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec + rel_ns;
    ts.tv_sec = (time_t)(total / 1000000000ull);
    ts.tv_nsec = (long)(total % 1000000000ull);
    return pthread_cond_timedwait(cv, mu, &ts);
#endif
}

/* 高精度睡眠至 CLOCK_MONOTONIC 绝对时间 */
static inline int nc_sleep_until_mono(const struct timespec *abs_mono)
{
#ifdef __APPLE__
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    const int64_t sec_diff = (int64_t)abs_mono->tv_sec - (int64_t)now.tv_sec;
    const int64_t nsec_diff = (int64_t)abs_mono->tv_nsec - (int64_t)now.tv_nsec;
    if (sec_diff < 0 || (sec_diff == 0 && nsec_diff <= 0)) {
        return 0;
    }
    const uint64_t rem_ns = (uint64_t)sec_diff * 1000000000ull + (uint64_t)nsec_diff;
    static uint32_t numer;
    static uint32_t denom;
    if (!__atomic_load_n(&denom, __ATOMIC_ACQUIRE)) {
        mach_timebase_info_data_t info;
        mach_timebase_info(&info);
        numer = info.numer;
        __atomic_store_n(&denom, info.denom, __ATOMIC_RELEASE);
    }
    const uint64_t ticks = (uint64_t)(((__uint128_t)rem_ns * denom) / numer);
    mach_wait_until(mach_absolute_time() + ticks);
    return 0;
#else
    return clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, abs_mono, NULL);
#endif
}

/* 获取当前线程的宿主机线程 ID */
static inline uint64_t nc_tid(void)
{
#ifdef __APPLE__
    uint64_t tid = 0;
    pthread_threadid_np(NULL, &tid);
    return tid;
#else
    return (uint64_t)gettid();
#endif
}

/* 设置当前线程名称（macOS 仅支持设置调用线程自身名称） */
static inline void nc_set_current_thread_name(const char *name)
{
    if (!name) {
        return;
    }
#ifdef __APPLE__
    char buf[64];
    snprintf(buf, sizeof(buf), "%s", name);
    pthread_setname_np(buf);
#else
    char buf[16];
    snprintf(buf, sizeof(buf), "%s", name);
    pthread_setname_np(pthread_self(), buf);
#endif
}

/* 在非 macOS 平台上由创建线程直接设置目标线程名称 */
static inline void nc_set_thread_name(pthread_t th, const char *name)
{
#ifdef __APPLE__
    (void)th;
    (void)name;
#else
    if (name) {
        char buf[16];
        snprintf(buf, sizeof(buf), "%s", name);
        pthread_setname_np(th, buf);
    }
#endif
}

/* 创建带非阻塞与 CLOEXEC 属性的 IPv4 UDP 套接字 */
static inline int nc_socket_dgram_nonblock(void)
{
#ifdef __APPLE__
    const int fd = socket(AF_INET, SOCK_DGRAM, 0);
    if (fd < 0) {
        return -1;
    }
    const int flags = fcntl(fd, F_GETFL, 0);
    if (flags < 0 || fcntl(fd, F_SETFL, flags | O_NONBLOCK) < 0 || fcntl(fd, F_SETFD, FD_CLOEXEC) < 0) {
        close(fd);
        return -1;
    }
    return fd;
#else
    return socket(AF_INET, SOCK_DGRAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
#endif
}

/* 创建指定大小的匿名共享内存文件描述符，支持多段 mmap 别名映射 */
static inline int nc_create_anon_shm(const char *tag, size_t size)
{
#ifdef __APPLE__
    static uint32_t seq;
    const uint32_t id = __atomic_fetch_add(&seq, 1u, __ATOMIC_RELAXED);
    char name[32];
    /* macOS shm_open 名称上限为 31 字节（含开头的 '/'） */
    snprintf(name, sizeof(name), "/hx%u_%u", (unsigned)getpid() & 0xffffu, id);
    int fd = shm_open(name, O_RDWR | O_CREAT | O_EXCL, 0600);
    if (fd >= 0) {
        shm_unlink(name);
        fcntl(fd, F_SETFD, FD_CLOEXEC);
        if (size == 0 || ftruncate(fd, (off_t)size) == 0) {
            return fd;
        }
        close(fd);
    }
    /* 若 shm_open 失败或受限，回退到立即解除链接的临时文件 */
    char tmpl[64];
    snprintf(tmpl, sizeof(tmpl), "/tmp/%s-XXXXXX", tag ? tag : "haku-based-mac");
    fd = mkstemp(tmpl);
    if (fd >= 0) {
        unlink(tmpl);
        fcntl(fd, F_SETFD, FD_CLOEXEC);
        if (size == 0 || ftruncate(fd, (off_t)size) == 0) {
            return fd;
        }
        close(fd);
    }
    return -1;
#else
#ifndef MFD_CLOEXEC
#define MFD_CLOEXEC 1u
#endif
    const int fd = (int)syscall(__NR_memfd_create, tag ? tag : "haku-based-mac-ram", MFD_CLOEXEC);
    if (fd < 0) {
        return -1;
    }
    if (size > 0 && ftruncate(fd, (off_t)size) != 0) {
        close(fd);
        return -1;
    }
    return fd;
#endif
}

#ifdef __cplusplus
}
#endif

#endif
