/*
 * haku-based-mac 原生核心前端 — 屏幕垂直同步（VSync）时钟桥接：
 * Android 通过 Choreographer 获取刷新回调；macOS 通过 CoreVideo CVDisplayLink
 * 获取显示器节拍并对齐到 CLOCK_MONOTONIC 后注入 NV2A，避免 59.94Hz 与 60Hz/120Hz
 * 面板之间产生周期性掉帧或撕裂抖动。
 */
#include "native/app/app.h"
#include "native/dev/dev.h"
#include "native/core/irq.h"

#ifdef __ANDROID__
#include <android/choreographer.h>
#include <android/looper.h>
#include <pthread.h>

static uint64_t g_vsync_ticks;

static void on_frame(long frame_ns, void *data)
{
    nc_dev_nv2a_display_vsync((uint64_t)frame_ns);
    __atomic_add_fetch(&g_vsync_ticks, 1, __ATOMIC_RELAXED);
    if (nc_paused()) {
        /* 模拟暂停时降低轮询频率，节省电量 */
        AChoreographer_postFrameCallbackDelayed(AChoreographer_getInstance(), on_frame, data, 200);
        return;
    }
    AChoreographer_postFrameCallback(AChoreographer_getInstance(), on_frame, data);
}

static void *vsync_thread(void *arg)
{
    ALooper_prepare(0);
    AChoreographer *c = AChoreographer_getInstance();
    if (!c) {
        nc_log("haku-based-mac-app", "vsync: no Choreographer; the vblank runs free");
        return NULL;
    }
    AChoreographer_postFrameCallback(c, on_frame, NULL);
    for (;;) {
        ALooper_pollOnce(-1, NULL, NULL, NULL);
    }
    return NULL;
}

void nc_vsync_start(void)
{
    pthread_t t;
    if (pthread_create(&t, NULL, vsync_thread, NULL) == 0) {
        pthread_detach(t);
    }
}

void nc_vsync_stop(void)
{
}

uint64_t nc_vsync_count(void)
{
    return __atomic_load_n(&g_vsync_ticks, __ATOMIC_RELAXED);
}

#elif defined(__APPLE__)
#include <CoreGraphics/CGDirectDisplay.h>
#include <CoreVideo/CVDisplayLink.h>
#include <mach/mach_time.h>
#include <pthread.h>
#include <time.h>

static CVDisplayLinkRef g_link;
static pthread_mutex_t g_vsync_mu = PTHREAD_MUTEX_INITIALIZER;
static mach_timebase_info_data_t g_tb;
static uint64_t g_vsync_ticks;

static uint64_t mono_now_ns(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
}

#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"

/* CoreVideo 垂直同步回调：将硬件时间戳对齐到宿主 CLOCK_MONOTONIC 基准并通知 NV2A */
static CVReturn mac_vsync_cb(CVDisplayLinkRef display_link, const CVTimeStamp *in_now,
                             const CVTimeStamp *in_output_time, CVOptionFlags flags_in,
                             CVOptionFlags *flags_out, void *ctx)
{
    (void)display_link;
    (void)in_output_time;
    (void)flags_in;
    (void)flags_out;
    (void)ctx;

    if (nc_paused()) {
        return kCVReturnSuccess;
    }
    const uint64_t mono_now = mono_now_ns();
    const uint64_t mach_now = mach_absolute_time();
    uint64_t vsync_ns = mono_now;
    if (in_now && (in_now->flags & kCVTimeStampHostTimeValid) && g_tb.denom != 0) {
        const int64_t diff_ticks = (int64_t)in_now->hostTime - (int64_t)mach_now;
        const int64_t diff_ns = (int64_t)(((__int128)diff_ticks * g_tb.numer) / g_tb.denom);
        if (diff_ns > -100000000ll && diff_ns < 100000000ll) {
            vsync_ns = (uint64_t)((int64_t)mono_now + diff_ns);
        }
    }
    nc_dev_nv2a_display_vsync(vsync_ns);
    const uint64_t n = __atomic_add_fetch(&g_vsync_ticks, 1, __ATOMIC_RELAXED);
    if (n == 1) {
        nc_log("haku-based-mac-app", "vsync: CVDisplayLink 已锁定显示器刷新节拍");
    }
    return kCVReturnSuccess;
}

void nc_vsync_start(void)
{
    pthread_mutex_lock(&g_vsync_mu);
    if (g_link) {
        pthread_mutex_unlock(&g_vsync_mu);
        return;
    }
    if (!g_tb.denom) {
        mach_timebase_info(&g_tb);
    }
    CVReturn rc = CVDisplayLinkCreateWithActiveCGDisplays(&g_link);
    if (rc != kCVReturnSuccess || !g_link) {
        /* 屏幕休眠或仅有主虚拟显示时 ActiveCGDisplays 可能为空，回退绑定 CGMainDisplayID */
        g_link = NULL;
        rc = CVDisplayLinkCreateWithCGDisplay(CGMainDisplayID(), &g_link);
    }
    if (rc != kCVReturnSuccess || !g_link) {
        g_link = NULL;
        pthread_mutex_unlock(&g_vsync_mu);
        nc_log("haku-based-mac-app", "vsync: CVDisplayLink 创建失败 (%d)，VBlank 将按自由节拍运行", (int)rc);
        return;
    }
    rc = CVDisplayLinkSetOutputCallback(g_link, mac_vsync_cb, NULL);
    if (rc != kCVReturnSuccess) {
        CVDisplayLinkRelease(g_link);
        g_link = NULL;
        pthread_mutex_unlock(&g_vsync_mu);
        nc_log("haku-based-mac-app", "vsync: CVDisplayLink 设置回调失败 (%d)，VBlank 将按自由节拍运行", (int)rc);
        return;
    }
    rc = CVDisplayLinkStart(g_link);
    if (rc != kCVReturnSuccess) {
        CVDisplayLinkRelease(g_link);
        g_link = NULL;
        pthread_mutex_unlock(&g_vsync_mu);
        nc_log("haku-based-mac-app", "vsync: CVDisplayLink 启动失败 (%d)，VBlank 将按自由节拍运行", (int)rc);
        return;
    }
    pthread_mutex_unlock(&g_vsync_mu);
}

void nc_vsync_stop(void)
{
    pthread_mutex_lock(&g_vsync_mu);
    if (g_link) {
        CVDisplayLinkStop(g_link);
        CVDisplayLinkRelease(g_link);
        g_link = NULL;
    }
    pthread_mutex_unlock(&g_vsync_mu);
}

#pragma clang diagnostic pop

uint64_t nc_vsync_count(void)
{
    return __atomic_load_n(&g_vsync_ticks, __ATOMIC_RELAXED);
}

#else

void nc_vsync_start(void)
{
}

void nc_vsync_stop(void)
{
}

uint64_t nc_vsync_count(void)
{
    return 0;
}

#endif
