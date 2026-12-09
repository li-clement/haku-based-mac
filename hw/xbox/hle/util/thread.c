/*
 * haku-based-mac HLE GPU — threads, events and timers over pthreads (thread.h).
 */
#include "hw/xbox/hle/util/thread.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>

static void monotonic_cond_init(pthread_cond_t *c)
{
#ifdef __APPLE__
    /* macOS 条件变量不支持 pthread_condattr_setclock，统一配合相对超时等待使用 */
    pthread_cond_init(c, NULL);
#else
    pthread_condattr_t a;
    pthread_condattr_init(&a);
    pthread_condattr_setclock(&a, CLOCK_MONOTONIC);
    pthread_cond_init(c, &a);
    pthread_condattr_destroy(&a);
#endif
}

void hle_cond_init(HleCond *c)
{
    monotonic_cond_init(&c->c);
}

void hle_cond_destroy(HleCond *c)
{
    pthread_cond_destroy(&c->c);
}

bool hle_cond_timedwait(HleCond *c, HleMutex *m, int ms)
{
#ifdef __APPLE__
    if (ms <= 0) {
        return false;
    }
    struct timespec rel = { ms / 1000, (long)(ms % 1000) * 1000000L };
    return pthread_cond_timedwait_relative_np(&c->c, &m->m, &rel) == 0;
#else
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    ts.tv_sec += ms / 1000;
    ts.tv_nsec += (long)(ms % 1000) * 1000000;
    if (ts.tv_nsec >= 1000000000) {
        ts.tv_sec++;
        ts.tv_nsec -= 1000000000;
    }
    return pthread_cond_timedwait(&c->c, &m->m, &ts) == 0;
#endif
}

#ifdef __APPLE__

void hle_sem_init(HleSem *s, int init)
{
    pthread_mutex_init(&s->m, NULL);
    pthread_cond_init(&s->c, NULL);
    s->count = init;
}

void hle_sem_destroy(HleSem *s)
{
    pthread_cond_destroy(&s->c);
    pthread_mutex_destroy(&s->m);
}

void hle_sem_post(HleSem *s)
{
    pthread_mutex_lock(&s->m);
    s->count++;
    pthread_cond_signal(&s->c);
    pthread_mutex_unlock(&s->m);
}

void hle_sem_wait(HleSem *s)
{
    pthread_mutex_lock(&s->m);
    while (s->count <= 0) {
        pthread_cond_wait(&s->c, &s->m);
    }
    s->count--;
    pthread_mutex_unlock(&s->m);
}

bool hle_sem_trywait(HleSem *s)
{
    pthread_mutex_lock(&s->m);
    const bool ok = s->count > 0;
    if (ok) {
        s->count--;
    }
    pthread_mutex_unlock(&s->m);
    return ok;
}

bool hle_sem_timedwait(HleSem *s, int ms)
{
    const int64_t deadline = hle_now_ns() + (int64_t)(ms > 0 ? ms : 0) * 1000000LL;
    pthread_mutex_lock(&s->m);
    while (s->count <= 0) {
        const int64_t rem = deadline - hle_now_ns();
        if (rem <= 0) {
            pthread_mutex_unlock(&s->m);
            return false;
        }
        struct timespec rel = { (time_t)(rem / 1000000000LL), (long)(rem % 1000000000LL) };
        if (pthread_cond_timedwait_relative_np(&s->c, &s->m, &rel) == ETIMEDOUT) {
            const bool ok = s->count > 0;
            if (ok) {
                s->count--;
            }
            pthread_mutex_unlock(&s->m);
            return ok;
        }
    }
    s->count--;
    pthread_mutex_unlock(&s->m);
    return true;
}

#else

void hle_sem_init(HleSem *s, int init)
{
    sem_init(&s->s, 0, (unsigned)init);
}

void hle_sem_destroy(HleSem *s)
{
    sem_destroy(&s->s);
}

void hle_sem_post(HleSem *s)
{
    sem_post(&s->s);
}

void hle_sem_wait(HleSem *s)
{
    while (sem_wait(&s->s) != 0 && errno == EINTR) {
    }
}

bool hle_sem_trywait(HleSem *s)
{
    return sem_trywait(&s->s) == 0;
}

bool hle_sem_timedwait(HleSem *s, int ms)
{
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    ts.tv_sec += ms / 1000;
    ts.tv_nsec += (long)(ms % 1000) * 1000000;
    if (ts.tv_nsec >= 1000000000) {
        ts.tv_sec++;
        ts.tv_nsec -= 1000000000;
    }
    int r;
    while ((r = sem_timedwait(&s->s, &ts)) != 0 && errno == EINTR) {
    }
    return r == 0;
}

#endif

void hle_event_init(HleEvent *e, bool set)
{
    pthread_mutex_init(&e->m, NULL);
    monotonic_cond_init(&e->c);
    e->set = set;
}

void hle_event_destroy(HleEvent *e)
{
    pthread_cond_destroy(&e->c);
    pthread_mutex_destroy(&e->m);
}

void hle_event_set(HleEvent *e)
{
    pthread_mutex_lock(&e->m);
    e->set = true;
    pthread_cond_broadcast(&e->c);
    pthread_mutex_unlock(&e->m);
}

void hle_event_reset(HleEvent *e)
{
    pthread_mutex_lock(&e->m);
    e->set = false;
    pthread_mutex_unlock(&e->m);
}

void hle_event_wait(HleEvent *e)
{
    pthread_mutex_lock(&e->m);
    while (!e->set) {
        pthread_cond_wait(&e->c, &e->m);
    }
    pthread_mutex_unlock(&e->m);
}

#ifdef __APPLE__
typedef struct HleThreadStartArg {
    void *(*fn)(void *);
    void *arg;
    char name[64];
} HleThreadStartArg;

/* macOS 仅允许在目标线程自身内部调用 pthread_setname_np */
static void *thread_start_trampoline(void *p)
{
    HleThreadStartArg *sa = (HleThreadStartArg *)p;
    void *(*fn)(void *) = sa->fn;
    void *arg = sa->arg;
    if (sa->name[0]) {
        pthread_setname_np(sa->name);
    }
    free(sa);
    return fn(arg);
}
#endif

void hle_thread_create(HleThread *t, const char *name, void *(*fn)(void *), void *arg, int mode)
{
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setstacksize(&attr, 8u << 20);
#ifdef __APPLE__
    HleThreadStartArg *sa = malloc(sizeof(*sa));
    if (!sa) {
        pthread_attr_destroy(&attr);
        return;
    }
    sa->fn = fn;
    sa->arg = arg;
    sa->name[0] = 0;
    if (name) {
        snprintf(sa->name, sizeof(sa->name), "%s", name);
    }
    const int rc = pthread_create(&t->t, &attr, thread_start_trampoline, sa);
    pthread_attr_destroy(&attr);
    if (rc != 0) {
        free(sa);
        return;
    }
#else
    pthread_create(&t->t, &attr, fn, arg);
    pthread_attr_destroy(&attr);
    if (name) {
        char n[16];
        snprintf(n, sizeof(n), "%s", name);
        pthread_setname_np(t->t, n);
    }
#endif
    if (mode == HLE_THREAD_DETACHED) {
        pthread_detach(t->t);
    }
}

void *hle_thread_join(HleThread *t)
{
    void *r = NULL;
    pthread_join(t->t, &r);
    return r;
}

/* ---- timers ---------------------------------------------------------------- */

struct HleTimer {
    void (*cb)(void *);
    void *opaque;
    int64_t deadline_ms;        /* -1: not armed */
    HleTimer *next;
};

static pthread_mutex_t g_tm = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t g_tc;
static HleTimer *g_timers;
static pthread_once_t g_tonce = PTHREAD_ONCE_INIT;

static void *timer_thread(void *arg)
{
#ifdef __APPLE__
    pthread_setname_np("hle-timers");
#endif
    pthread_mutex_lock(&g_tm);
    for (;;) {
        int64_t now = hle_now_ms(), next = INT64_MAX;
        HleTimer *due = NULL;
        for (HleTimer *t = g_timers; t; t = t->next) {
            if (t->deadline_ms >= 0 && t->deadline_ms <= now) {
                due = t;
                break;
            }
            if (t->deadline_ms >= 0 && t->deadline_ms < next) {
                next = t->deadline_ms;
            }
        }
        if (due) {
            due->deadline_ms = -1;
            pthread_mutex_unlock(&g_tm);
            due->cb(due->opaque);
            pthread_mutex_lock(&g_tm);
            continue;
        }
        if (next == INT64_MAX) {
            pthread_cond_wait(&g_tc, &g_tm);
        } else {
#ifdef __APPLE__
            int64_t rem_ms = next - now;
            if (rem_ms < 1) {
                rem_ms = 1;
            }
            struct timespec rel = { (time_t)(rem_ms / 1000), (long)(rem_ms % 1000) * 1000000L };
            pthread_cond_timedwait_relative_np(&g_tc, &g_tm, &rel);
#else
            struct timespec ts = { (time_t)(next / 1000), (long)(next % 1000) * 1000000 };
            pthread_cond_timedwait(&g_tc, &g_tm, &ts);
#endif
        }
    }
    return arg;
}

static void timers_start(void)
{
    monotonic_cond_init(&g_tc);
    pthread_t t;
    pthread_create(&t, NULL, timer_thread, NULL);
#ifndef __APPLE__
    pthread_setname_np(t, "hle-timers");
#endif
    pthread_detach(t);
}

HleTimer *hle_timer_new(void (*cb)(void *), void *opaque)
{
    pthread_once(&g_tonce, timers_start);
    HleTimer *t = calloc(1, sizeof(*t));
    t->cb = cb;
    t->opaque = opaque;
    t->deadline_ms = -1;
    pthread_mutex_lock(&g_tm);
    t->next = g_timers;
    g_timers = t;
    pthread_mutex_unlock(&g_tm);
    return t;
}

void hle_timer_mod(HleTimer *t, int64_t deadline_ms)
{
    pthread_mutex_lock(&g_tm);
    t->deadline_ms = deadline_ms;
    pthread_cond_broadcast(&g_tc);
    pthread_mutex_unlock(&g_tm);
}
