/*
 * haku-based-mac 原生核心 macOS 桌面前端 (haku-based-mac)：
 * 1. 基于 SDL3 创建支持 Metal 与 Retina 高像素密度的桌面窗口，提取 CAMetalLayer
 *    作为 HleMacWindow 交给 HLE GPU 的 Vulkan Swapchain 呈帧器绘制；
 * 2. 通过 macOS CoreVideo CVDisplayLink 将显示器刷新时钟接入 NV2A；
 * 3. 在独立线程上执行 nc_core_boot 与 nc_core_run（并接管 SIGSEGV/SIGBUS/SIGILL）；
 * 4. 映射最多 4 路物理手柄（含震动反馈）及 Player 1 桌面键盘快捷键；
 * 5. 提供暂停、静音、快速存档、画面比例、FXAA、SGSR 上采样与全屏热键。
 */
#include "native/app/app.h"
#include "native/app/mac_cheats.h"
#include "native/app/mac_menu.h"
#include "native/compat/platform.h"
#include "native/compat/sigctx.h"
#include "native/core/cheats.h"
#include "native/core/core.h"
#include "native/core/mmio.h"
#include "native/core/mods.h"
#include "native/core/options.h"
#include "native/dev/usb.h"
#include "native/hle/hle_native.h"
#include "native/kernel/kernel.h"
#include "native/net/net.h"
#include "native/state/save.h"
#include "hw/xbox/hle/vk/back.h"
#include "hw/xbox/hle/vk/display.h"

#include <SDL3/SDL.h>
#include <SDL3/SDL_metal.h>
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <mach-o/dyld.h>
#include <pthread.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

/* 音频与 HLE 内部声明 */
void nc_audio_set_paused(bool on);
bool hle_pb_active(void);

static NcCore g_core;
static int g_disc_fd = -1;
static SDL_AtomicInt g_core_state;   /* 0: 启动中, 1: 运行中, -1: 已停止/失败 */
static SDL_AtomicInt g_boot_failed;  /* 1: nc_core_boot 失败 */
static volatile sig_atomic_t g_sig_quit;

/* 窗口与画面运行时状态（用于热键切换与标题栏展示） */
static int g_cur_aspect = NC_ASPECT_AUTO;
static bool g_cur_fxaa;
static int g_cur_upscale = NC_UPSCALE_BILINEAR;
static bool g_cur_paused;
static bool g_cur_muted;

/* 手柄槽位与震动缓存（最多支持 4 名 Xbox 玩家） */
static SDL_Gamepad *g_pads[4];
static SDL_JoystickID g_pad_ids[4];
static uint16_t g_rumble_l[4];
static uint16_t g_rumble_r[4];
static bool g_explicit_pad_mask;

/* 快速存档异步任务状态 */
static char g_quicksave_path[PATH_MAX];
static SDL_AtomicInt g_save_busy;
static pthread_mutex_t g_save_msg_mu = PTHREAD_MUTEX_INITIALIZER;
static char g_save_msg[128];
static uint64_t g_save_msg_until_ms;

static uint64_t mono_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000ull + (uint64_t)ts.tv_nsec / 1000000ull;
}

static int16_t clamp16(int v)
{
    return (int16_t)(v > 32767 ? 32767 : v < -32767 ? -32767 : v);
}

/* 递归创建目录（忽略已存在目录的 EEXIST 错误） */
static bool mkdir_p(const char *path)
{
    if (!path || !path[0]) {
        return false;
    }
    char buf[PATH_MAX];
    size_t n = strlen(path);
    if (n >= sizeof(buf)) {
        return false;
    }
    memcpy(buf, path, n + 1);
    while (n > 1 && buf[n - 1] == '/') {
        buf[--n] = 0;
    }
    for (char *p = buf + 1; *p; p++) {
        if (*p == '/') {
            *p = 0;
            if (mkdir(buf, 0775) != 0 && errno != EEXIST) {
                return false;
            }
            *p = '/';
        }
    }
    if (mkdir(buf, 0775) != 0 && errno != EEXIST) {
        return false;
    }
    return true;
}

/* 创建 Xbox 硬磁盘目录及 Partition0~Partition5 子目录 */
static void make_hdd(const char *root)
{
    char p[PATH_MAX];
    mkdir_p(root);
    for (int i = 0; i <= 5; i++) {
        snprintf(p, sizeof(p), "%s/Partition%d", root, i);
        mkdir_p(p);
    }
}

/* 计算与 hdd 目录同级的父目录，用于存放 hle 着色器缓存及 states 存档 */
static void compute_parent_dir(const char *path, char *out, size_t out_len)
{
    snprintf(out, out_len, "%s", path);
    size_t len = strlen(out);
    while (len > 1 && out[len - 1] == '/') {
        out[--len] = 0;
    }
    char *slash = strrchr(out, '/');
    if (!slash) {
        snprintf(out, out_len, ".");
    } else if (slash == out) {
        out[1] = 0;
    } else {
        *slash = 0;
    }
}

/* 合并两个手柄输入状态：数字按键取并集，模拟按键取最大值，摇杆取幅值更大者 */
static void merge_pad(NcPadState *s, const NcPadState *o)
{
    s->buttons |= o->buttons;
    for (unsigned i = 0; i < 8; i++) {
        if (o->analog[i] > s->analog[i]) {
            s->analog[i] = o->analog[i];
        }
    }
    if (abs(o->lx) + abs(o->ly) > abs(s->lx) + abs(s->ly)) {
        s->lx = o->lx;
        s->ly = o->ly;
    }
    if (abs(o->rx) + abs(o->ry) > abs(s->rx) + abs(s->ry)) {
        s->rx = o->rx;
        s->ry = o->ry;
    }
}

/* 从 SDL3 标准手柄读取状态并映射为 Xbox Duke 控制器布局 */
static void read_gamepad(SDL_Gamepad *p, NcPadState *s)
{
    static const SDL_GamepadButton k_analog[6] = {
        SDL_GAMEPAD_BUTTON_SOUTH,          SDL_GAMEPAD_BUTTON_EAST,
        SDL_GAMEPAD_BUTTON_WEST,           SDL_GAMEPAD_BUTTON_NORTH,
        SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER, SDL_GAMEPAD_BUTTON_LEFT_SHOULDER,
    };
    static const struct {
        SDL_GamepadButton b;
        uint16_t bit;
    } k_digital[] = {
        {SDL_GAMEPAD_BUTTON_DPAD_UP, NC_PAD_DPAD_UP},
        {SDL_GAMEPAD_BUTTON_DPAD_DOWN, NC_PAD_DPAD_DOWN},
        {SDL_GAMEPAD_BUTTON_DPAD_LEFT, NC_PAD_DPAD_LEFT},
        {SDL_GAMEPAD_BUTTON_DPAD_RIGHT, NC_PAD_DPAD_RIGHT},
        {SDL_GAMEPAD_BUTTON_START, NC_PAD_START},
        {SDL_GAMEPAD_BUTTON_BACK, NC_PAD_BACK},
        {SDL_GAMEPAD_BUTTON_LEFT_STICK, NC_PAD_LTHUMB},
        {SDL_GAMEPAD_BUTTON_RIGHT_STICK, NC_PAD_RTHUMB},
    };
    for (unsigned i = 0; i < 6; i++) {
        if (SDL_GetGamepadButton(p, k_analog[i])) {
            s->analog[i] = 0xFF;
        }
    }
    for (unsigned i = 0; i < sizeof(k_digital) / sizeof(k_digital[0]); i++) {
        if (SDL_GetGamepadButton(p, k_digital[i].b)) {
            s->buttons |= k_digital[i].bit;
        }
    }
    const int lt = SDL_GetGamepadAxis(p, SDL_GAMEPAD_AXIS_LEFT_TRIGGER) >> 7;
    const int rt = SDL_GetGamepadAxis(p, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER) >> 7;
    if (lt > s->analog[6]) {
        s->analog[6] = (uint8_t)(lt > 255 ? 255 : lt);
    }
    if (rt > s->analog[7]) {
        s->analog[7] = (uint8_t)(rt > 255 ? 255 : rt);
    }
    const int lx = SDL_GetGamepadAxis(p, SDL_GAMEPAD_AXIS_LEFTX);
    const int ly = -SDL_GetGamepadAxis(p, SDL_GAMEPAD_AXIS_LEFTY);
    const int rx = SDL_GetGamepadAxis(p, SDL_GAMEPAD_AXIS_RIGHTX);
    const int ry = -SDL_GetGamepadAxis(p, SDL_GAMEPAD_AXIS_RIGHTY);
    if (abs(lx) + abs(ly) > abs(s->lx) + abs(s->ly)) {
        s->lx = clamp16(lx);
        s->ly = clamp16(ly);
    }
    if (abs(rx) + abs(ry) > abs(s->rx) + abs(s->ry)) {
        s->rx = clamp16(rx);
        s->ry = clamp16(ry);
    }
}

/* 读取宿主键盘状态并映射为 Player 1 控制器输入（带组合修饰键时不干扰系统快捷键） */
static void read_keyboard(NcPadState *out)
{
    memset(out, 0, sizeof(*out));
    const SDL_Keymod mod = SDL_GetModState();
    if (mod & (SDL_KMOD_GUI | SDL_KMOD_CTRL | SDL_KMOD_ALT)) {
        return;
    }
    int nkeys = 0;
    const bool *k = SDL_GetKeyboardState(&nkeys);
    if (!k) {
        return;
    }
    /* 十字键 */
    if (SDL_SCANCODE_UP < nkeys && k[SDL_SCANCODE_UP]) {
        out->buttons |= NC_PAD_DPAD_UP;
    }
    if (SDL_SCANCODE_DOWN < nkeys && k[SDL_SCANCODE_DOWN]) {
        out->buttons |= NC_PAD_DPAD_DOWN;
    }
    if (SDL_SCANCODE_LEFT < nkeys && k[SDL_SCANCODE_LEFT]) {
        out->buttons |= NC_PAD_DPAD_LEFT;
    }
    if (SDL_SCANCODE_RIGHT < nkeys && k[SDL_SCANCODE_RIGHT]) {
        out->buttons |= NC_PAD_DPAD_RIGHT;
    }
    /* Start / Back 与左右摇杆按下 */
    if ((SDL_SCANCODE_RETURN < nkeys && k[SDL_SCANCODE_RETURN]) ||
        (SDL_SCANCODE_SPACE < nkeys && k[SDL_SCANCODE_SPACE])) {
        out->buttons |= NC_PAD_START;
    }
    if ((SDL_SCANCODE_BACKSPACE < nkeys && k[SDL_SCANCODE_BACKSPACE]) ||
        (SDL_SCANCODE_TAB < nkeys && k[SDL_SCANCODE_TAB])) {
        out->buttons |= NC_PAD_BACK;
    }
    if (SDL_SCANCODE_1 < nkeys && k[SDL_SCANCODE_1]) {
        out->buttons |= NC_PAD_LTHUMB;
    }
    if (SDL_SCANCODE_2 < nkeys && k[SDL_SCANCODE_2]) {
        out->buttons |= NC_PAD_RTHUMB;
    }
    /* 左摇杆（WASD） */
    int lx = 0, ly = 0;
    if (SDL_SCANCODE_A < nkeys && k[SDL_SCANCODE_A]) {
        lx -= 32767;
    }
    if (SDL_SCANCODE_D < nkeys && k[SDL_SCANCODE_D]) {
        lx += 32767;
    }
    if (SDL_SCANCODE_W < nkeys && k[SDL_SCANCODE_W]) {
        ly += 32767;
    }
    if (SDL_SCANCODE_S < nkeys && k[SDL_SCANCODE_S]) {
        ly -= 32767;
    }
    out->lx = clamp16(lx);
    out->ly = clamp16(ly);
    /* A / B / X / Y / Black / White / LT / RT */
    if ((SDL_SCANCODE_J < nkeys && k[SDL_SCANCODE_J]) ||
        (SDL_SCANCODE_Z < nkeys && k[SDL_SCANCODE_Z])) {
        out->analog[0] = 0xFF;
    }
    if ((SDL_SCANCODE_K < nkeys && k[SDL_SCANCODE_K]) ||
        (SDL_SCANCODE_X < nkeys && k[SDL_SCANCODE_X])) {
        out->analog[1] = 0xFF;
    }
    if ((SDL_SCANCODE_U < nkeys && k[SDL_SCANCODE_U]) ||
        (SDL_SCANCODE_C < nkeys && k[SDL_SCANCODE_C])) {
        out->analog[2] = 0xFF;
    }
    if ((SDL_SCANCODE_I < nkeys && k[SDL_SCANCODE_I]) ||
        (SDL_SCANCODE_V < nkeys && k[SDL_SCANCODE_V])) {
        out->analog[3] = 0xFF;
    }
    if ((SDL_SCANCODE_O < nkeys && k[SDL_SCANCODE_O]) ||
        (SDL_SCANCODE_H < nkeys && k[SDL_SCANCODE_H])) {
        out->analog[4] = 0xFF;
    }
    if ((SDL_SCANCODE_N < nkeys && k[SDL_SCANCODE_N]) ||
        (SDL_SCANCODE_G < nkeys && k[SDL_SCANCODE_G])) {
        out->analog[5] = 0xFF;
    }
    if (SDL_SCANCODE_Q < nkeys && k[SDL_SCANCODE_Q]) {
        out->analog[6] = 0xFF;
    }
    if (SDL_SCANCODE_E < nkeys && k[SDL_SCANCODE_E]) {
        out->analog[7] = 0xFF;
    }
}

/* 按当前已连接的物理手柄更新 USB OHCI 端口掩码（非显式指定 pads= 时默认始终保留 Player 1） */
static void sync_ohci_pad_mask(void)
{
    if (g_explicit_pad_mask) {
        return;
    }
    unsigned mask = 1u;
    for (unsigned i = 0; i < 4; i++) {
        if (g_pads[i]) {
            mask |= (1u << i);
        }
    }
    nc_dev_ohci_set_pads(mask);
}

static void attach_gamepad(SDL_JoystickID id)
{
    for (unsigned i = 0; i < 4; i++) {
        if (g_pads[i] && g_pad_ids[i] == id) {
            return;
        }
    }
    for (unsigned i = 0; i < 4; i++) {
        if (!g_pads[i]) {
            SDL_Gamepad *gp = SDL_OpenGamepad(id);
            if (!gp) {
                nc_log("haku-based-mac-app", "手柄打开失败 (id=%u): %s", (unsigned)id, SDL_GetError());
                return;
            }
            g_pads[i] = gp;
            g_pad_ids[i] = SDL_GetGamepadID(gp);
            g_rumble_l[i] = g_rumble_r[i] = 0;
            const char *name = SDL_GetGamepadName(gp);
            nc_log("haku-based-mac-app", "手柄已接入 Player %u: %s", i + 1, name ? name : "未知手柄");
            sync_ohci_pad_mask();
            return;
        }
    }
}

static void detach_gamepad(SDL_JoystickID id)
{
    for (unsigned i = 0; i < 4; i++) {
        if (g_pads[i] && g_pad_ids[i] == id) {
            const char *name = SDL_GetGamepadName(g_pads[i]);
            nc_log("haku-based-mac-app", "手柄已断开 Player %u: %s", i + 1, name ? name : "未知手柄");
            SDL_CloseGamepad(g_pads[i]);
            g_pads[i] = NULL;
            g_pad_ids[i] = 0;
            g_rumble_l[i] = g_rumble_r[i] = 0;
            sync_ohci_pad_mask();
            return;
        }
    }
}

/* 退出前输出未处理的 Guest/Host 硬件故障信息 */
static void dump_guest_bytes(const NcVm *vm, const char *what, uint32_t va, unsigned len)
{
    char buf[512];
    int n = snprintf(buf, sizeof(buf), "haku-based-mac:   %s %08x:", what, va);
    for (unsigned i = 0; i < len && n < (int)sizeof(buf) - 4; i++) {
        if (nc_vm_phys(vm, va + i) == UINT32_MAX) {
            n += snprintf(buf + n, sizeof(buf) - (size_t)n, " ..");
        } else {
            n += snprintf(buf + n, sizeof(buf) - (size_t)n, " %02x", *(const uint8_t *)nc_vm_host(vm, va + i));
        }
    }
    buf[n++] = '\n';
    write(2, buf, (size_t)n);
}

static void on_fault(int sig, siginfo_t *info, void *ctx)
{
    if (g_core.vm.base && nc_core_fault(&g_core, sig, info, ctx)) {
        return;
    }
    const uintptr_t host_pc = nc_sig_pc(ctx);
    const uintptr_t host_sp = nc_sig_sp(ctx);
    const uint64_t guest = g_core.vm.base ? nc_vm_guest_of(&g_core.vm, info->si_addr) : UINT64_MAX;
    const uint32_t eip = g_core.cpu ? nc_cpu_guest_eip_at(g_core.cpu, host_pc) : 0;
    char buf[256];
    int n = snprintf(buf, sizeof(buf),
                     "haku-based-mac: 未恢复故障 sig=%d host_pc=%llx sp=%llx addr=%p guest_addr=%s%llx guest_eip=%08x\n",
                     sig, (unsigned long long)host_pc, (unsigned long long)host_sp, info->si_addr,
                     guest == UINT64_MAX ? "host:" : "",
                     (unsigned long long)(guest == UINT64_MAX ? 0 : guest), eip);
    write(2, buf, (size_t)n);
    Dl_info dl;
    if (!eip && dladdr((void *)host_pc, &dl) && dl.dli_fbase) {
        n = snprintf(buf, sizeof(buf), "haku-based-mac:   host %s+0x%llx (%s)\n", dl.dli_fname,
                     (unsigned long long)(host_pc - (uintptr_t)dl.dli_fbase),
                     dl.dli_sname ? dl.dli_sname : "?");
        write(2, buf, (size_t)n);
    }
    if (eip && g_core.vm.base) {
        dump_guest_bytes(&g_core.vm, "code", eip - 16, 48);
        dump_guest_bytes(&g_core.vm, "stack", (uint32_t)nc_sig_reg(ctx, 8), 48);
    }
    nc_mmio_dump_stats(2);
    nc_kernel_dump_recent(2);
    nc_kernel_dump_threads(&g_core.kernel, 2);
    _exit(3);
}

static void on_term_signal(int sig)
{
    (void)sig;
    g_sig_quit = 1;
}

static void install_signal_handlers(void)
{
    struct sigaction sa = {0};
    sa.sa_sigaction = on_fault;
    sa.sa_flags = SA_SIGINFO;
    sigemptyset(&sa.sa_mask);
    sigaction(SIGSEGV, &sa, NULL);
    sigaction(SIGBUS, &sa, NULL);
    sigaction(SIGILL, &sa, NULL);

    struct sigaction term = {0};
    term.sa_handler = on_term_signal;
    sigemptyset(&term.sa_mask);
    sigaction(SIGINT, &term, NULL);
    sigaction(SIGTERM, &term, NULL);
}

/* 后台执行快速存档，避免阻塞 UI 呈帧循环与事件处理 */
static void *quicksave_thread(void *arg)
{
    (void)arg;
    const char *err = nc_state_save(g_quicksave_path);
    pthread_mutex_lock(&g_save_msg_mu);
    if (!err) {
        nc_log("haku-based-mac-app", "快速存档完成: %s", g_quicksave_path);
        snprintf(g_save_msg, sizeof(g_save_msg), "Saved");
    } else {
        nc_log("haku-based-mac-app", "快速存档失败: %s", err);
        snprintf(g_save_msg, sizeof(g_save_msg), "SaveErr: %.64s", err);
    }
    g_save_msg_until_ms = mono_ms() + 2500ull;
    pthread_mutex_unlock(&g_save_msg_mu);
    SDL_SetAtomicInt(&g_save_busy, 0);
    return NULL;
}

static void trigger_quicksave(void)
{
    if (SDL_GetAtomicInt(&g_core_state) != 1) {
        nc_log("haku-based-mac-app", "快速存档跳过：模拟核心未处于运行状态");
        return;
    }
    if (!hle_pb_active()) {
        pthread_mutex_lock(&g_save_msg_mu);
        snprintf(g_save_msg, sizeof(g_save_msg), "SaveErr: NotPB");
        g_save_msg_until_ms = mono_ms() + 2000ull;
        pthread_mutex_unlock(&g_save_msg_mu);
        nc_log("haku-based-mac-app", "快速存档跳过：当前仅支持 push-buffer 模式存档");
        return;
    }
    if (!SDL_CompareAndSwapAtomicInt(&g_save_busy, 0, 1)) {
        return;
    }
    pthread_t th;
    if (pthread_create(&th, NULL, quicksave_thread, NULL) == 0) {
        pthread_detach(th);
    } else {
        SDL_SetAtomicInt(&g_save_busy, 0);
    }
}

static void *core_thread(void *arg)
{
    (void)arg;
    nc_set_current_thread_name("haku-based.cpu");
    if (!nc_core_boot(&g_core, g_disc_fd)) {
        nc_log("haku-based-mac-app", "core: 启动失败%s%s", nc_hle_fatal() ? ": " : "",
               nc_hle_fatal() ? nc_hle_fatal() : "");
        if (!nc_hle_fatal()) {
            nc_hle_set_fatal(NC_FATAL_BOOT, "Xbox 镜像引导失败");
        }
        SDL_SetAtomicInt(&g_boot_failed, 1);
        SDL_SetAtomicInt(&g_core_state, -1);
        return NULL;
    }
    SDL_SetAtomicInt(&g_core_state, 1);
    nc_core_run(&g_core);
    nc_log("haku-based-mac-app", "core: 模拟线程已结束");
    SDL_SetAtomicInt(&g_core_state, -1);
    return NULL;
}

static const char *aspect_label(int mode)
{
    switch (mode) {
    case NC_ASPECT_4_3:
        return "4:3";
    case NC_ASPECT_16_9:
        return "16:9";
    case NC_ASPECT_STRETCH:
        return "Stretch";
    default:
        return "Auto";
    }
}

static const char *aspect_arg(int mode)
{
    switch (mode) {
    case NC_ASPECT_4_3:
        return "4:3";
    case NC_ASPECT_16_9:
        return "16:9";
    case NC_ASPECT_STRETCH:
        return "stretch";
    default:
        return "auto";
    }
}

static const char *fatal_title_for_kind(int kind)
{
    switch (kind) {
    case NC_FATAL_DRIVER:
        return "图形驱动不兼容";
    case NC_FATAL_TITLE:
        return "游戏暂不支持";
    case NC_FATAL_STATE:
        return "存档加载失败";
    case NC_FATAL_GPU_LOST:
        return "图形设备连接丢失";
    case NC_FATAL_BOOT:
        return "无法启动 Xbox 镜像";
    default:
        return "模拟器运行出错";
    }
}

/* 同步菜单栏状态；has_game=false 表示处于默认待机封面界面 */
static bool g_has_game;

static void sync_menu_state(bool fullscreen, const char *data_dir)
{
    NcMacMenuState st = {
        .has_game = g_has_game,
        .paused = g_cur_paused,
        .muted = g_cur_muted,
        .aspect = g_cur_aspect,
        .fxaa = g_cur_fxaa,
        .upscale = g_cur_upscale,
        .fullscreen = fullscreen,
        .has_quicksave = g_quicksave_path[0] && access(g_quicksave_path, F_OK) == 0,
        .cheats_enabled = nc_mac_cheats_enabled_count(),
        .cheats_available = nc_mac_cheats_item_count(),
        .data_dir = data_dir,
    };
    nc_mac_menu_sync(&st);
}

/* 若以 macOS .app Bundle 运行，自动启用 Bundle 内嵌的 Vulkan Loader 与 MoltenVK ICD */
static void configure_bundle_env(void)
{
    char exe[PATH_MAX] = "";
    uint32_t sz = sizeof(exe);
    if (_NSGetExecutablePath(exe, &sz) != 0) {
        return;
    }
    char real_exe[PATH_MAX] = "";
    if (!realpath(exe, real_exe)) {
        snprintf(real_exe, sizeof(real_exe), "%s", exe);
    }
    char macos_dir[PATH_MAX];
    compute_parent_dir(real_exe, macos_dir, sizeof(macos_dir));
    char contents_dir[PATH_MAX];
    compute_parent_dir(macos_dir, contents_dir, sizeof(contents_dir));

    char vk_lib[PATH_MAX], icd[PATH_MAX];
    snprintf(vk_lib, sizeof(vk_lib), "%s/Frameworks/libvulkan.1.dylib", contents_dir);
    snprintf(icd, sizeof(icd), "%s/Resources/vulkan/icd.d/MoltenVK_icd.json", contents_dir);
    if (access(vk_lib, R_OK) == 0) {
        setenv("HAKU_BASED_MAC_VULKAN_LIB", vk_lib, 0);
    }
    if (!getenv("VK_DRIVER_FILES") && !getenv("VK_ICD_FILENAMES") && access(icd, R_OK) == 0) {
        setenv("VK_DRIVER_FILES", icd, 0);
    }
    /* 禁用 Metal fast-math 以保持 nvdot / zclip / isnan 精度，并开启警告级 MoltenVK 日志 */
    setenv("MVK_CONFIG_FAST_MATH_ENABLED", "0", 0);
    setenv("MVK_CONFIG_LOG_LEVEL", "2", 0);
}

/* 当前可执行文件的真实路径，用于定位 App 包内的金手指资源 */
static void current_exe_path(char *out, size_t cap)
{
    char exe[PATH_MAX] = "";
    uint32_t sz = sizeof(exe);
    out[0] = 0;
    if (_NSGetExecutablePath(exe, &sz) != 0) {
        return;
    }
    if (!realpath(exe, out)) {
        snprintf(out, cap, "%s", exe);
    }
}

static void print_usage(void)
{
    printf(
        "用法: haku-based-mac <disc.iso | dash | none> [选项...]\n"
        "\n桌面选项:\n"
        "  hdd=DIR                 指定 Xbox 虚拟硬盘目录（默认 ~/Library/Application Support/haku-based-mac/hdd）\n"
        "  aspect=auto|4:3|16:9|stretch  显示比例（默认 auto）\n"
        "  fxaa=0|1                是否开启 FXAA 后处理抗锯齿（默认 0）\n"
        "  upscale=bilinear|sgsr   画面放大算法（默认 bilinear）\n"
        "  width=W / height=H      初始窗口逻辑尺寸（默认 1280x720）\n"
        "  fullscreen=0|1          是否全屏启动（默认 0）\n"
        "  mute=0|1                是否静音启动（默认 0）\n"
        "  autoclose=MS            运行指定毫秒后自动优雅退出（自动化验证用）\n"
        "  frames=N                成功呈帧 N 次后自动优雅退出（自动化验证用）\n"
        "\n透传核心选项:\n"
        "  scale=N  video=HEX  avpack=hdtv|standard|svideo|scart|vga  lang=N\n"
        "  uncap    asyncpipe=0|1  prebuild=0|1  loadstate=FILE  mods=FILE\n"
        "  xcheat=FILE|STATES  启用 .etm/.xbtf 金手指文件（STATES 为每个选项的 1/0 序列）\n"
        "  cheat=NAME          启用 cheats.txt 中的实时代码（NAME=* 表示全部）\n"
        "  cheats_dir=DIR      指定内置金手指目录（默认 App 内 Resources/cheats）\n"
        "  pads=HEX net=off|nat|lan|kai  relaunch  dash\n"
        "\n快捷键:\n"
        "  WASD / 方向键  左摇杆 / 十字键       J,K,U,I (Z,X,C,V)  A, B, X, Y\n"
        "  Q / E          LT / RT               N,O (G,H)          White / Black\n"
        "  Enter / Space  Start                 Backspace / Tab    Back\n"
        "  1 / 2          LThumb / RThumb\n"
        "  F1 / Cmd+P     暂停/恢复              F2 / Cmd+M         静音开关\n"
        "  F5             快速存档               F6                 切换显示比例\n"
        "  F7             FXAA 开关              F8                 切换 Bilinear/SGSR\n"
        "  F11 / Cmd+F    全屏开关               Esc / Cmd+Q        退出\n"
        "  Cmd+K          金手指管理器\n");
}

int main(int argc, char **argv)
{
    configure_bundle_env();

    /* 过滤 macOS LaunchServices 附加参数（如 Finder 双击传入的 -psn_*） */
    int clean_argc = 0;
    char *clean_argv[64];
    clean_argv[clean_argc++] = argv[0];
    for (int i = 1; i < argc && clean_argc < 63; i++) {
        if (!strncmp(argv[i], "-psn_", 5)) {
            continue;
        }
        if (!strcmp(argv[i], "-NSDocumentRevisionsDebugMode") && i + 1 < argc) {
            i++;
            continue;
        }
        clean_argv[clean_argc++] = argv[i];
    }
    clean_argv[clean_argc] = NULL;
    argc = clean_argc;
    argv = clean_argv;

    if (argc >= 2 && (!strcmp(argv[1], "-h") || !strcmp(argv[1], "--help"))) {
        print_usage();
        return 0;
    }

    const char *disc = (argc >= 2) ? argv[1] : "idle";
    g_has_game = strcmp(disc, "idle") != 0;

    char resolved_disc[PATH_MAX] = "";
    if (g_has_game && strcmp(disc, "dash") != 0 && strcmp(disc, "none") != 0) {
        if (realpath(disc, resolved_disc) != NULL) {
            disc = resolved_disc;
        }
    }

    const char *home = getenv("HOME");
    char hdd[PATH_MAX];
    if (home && home[0]) {
        snprintf(hdd, sizeof(hdd), "%s/Library/Application Support/haku-based-mac/hdd", home);
    } else {
        snprintf(hdd, sizeof(hdd), "/tmp/haku-based-mac/hdd");
    }

    int win_w = 1280, win_h = 720;
    bool fullscreen = false;
    bool start_mute = false;
    bool is_dash = false;
    uint64_t autoclose_ms = 0;
    uint64_t stop_frames = 0;
    /* 金手指相关命令行参数（交给 mac_cheats 统一解析与持久化） */
    const char *cli_xcheats[16], *cli_cheats[64];
    int n_cli_xcheats = 0, n_cli_cheats = 0;
    bool cli_has_mods = false;
    const char *cli_cheats_dir = NULL;

    NcOptions opt;
    nc_options_init(&opt);

    if (!g_has_game) {
        g_disc_fd = -1;
    } else if (!strcmp(disc, "dash")) {
        nc_core_set_dashboard(true);
        is_dash = true;
        g_disc_fd = -1;
    } else if (!strcmp(disc, "none")) {
        g_disc_fd = -1;
    } else {
        g_disc_fd = open(disc, O_RDONLY | O_CLOEXEC);
        if (g_disc_fd < 0) {
            char detail[PATH_MAX + 128];
            snprintf(detail, sizeof(detail), "无法打开文件：\n%s\n\n原因：%s", disc, strerror(errno));
            fprintf(stderr, "haku-based-mac: 无法打开镜像 %s: %s\n", disc, strerror(errno));
            nc_mac_show_error("无法打开游戏镜像", detail);
            return 2;
        }
    }

    for (int i = 2; i < argc; i++) {
        const char *arg = argv[i];
        if (!strncmp(arg, "pads=", 5)) {
            g_explicit_pad_mask = true;
        }
        if (!strcmp(arg, "dash")) {
            is_dash = true;
        }
        if (!strncmp(arg, "xcheat=", 7)) {
            if (n_cli_xcheats < 16) {
                cli_xcheats[n_cli_xcheats++] = arg + 7;
            }
            continue;
        }
        if (!strncmp(arg, "cheat=", 6)) {
            if (n_cli_cheats < 64) {
                cli_cheats[n_cli_cheats++] = arg + 6;
            }
            continue;
        }
        if (!strncmp(arg, "cheats_dir=", 11)) {
            cli_cheats_dir = arg + 11;
            continue;
        }
        cli_has_mods |= !strncmp(arg, "mods=", 5);
        if (nc_option(&opt, arg)) {
            continue;
        }
        if (!strncmp(arg, "hdd=", 4)) {
            snprintf(hdd, sizeof(hdd), "%s", arg + 4);
        } else if (!strncmp(arg, "aspect=", 7)) {
            const char *a = arg + 7;
            g_cur_aspect = !strcmp(a, "4:3")       ? NC_ASPECT_4_3
                         : !strcmp(a, "16:9")    ? NC_ASPECT_16_9
                         : !strcmp(a, "stretch") ? NC_ASPECT_STRETCH
                                                 : NC_ASPECT_AUTO;
        } else if (!strncmp(arg, "fxaa=", 5)) {
            g_cur_fxaa = atoi(arg + 5) != 0;
        } else if (!strncmp(arg, "upscale=", 8)) {
            g_cur_upscale = !strcmp(arg + 8, "sgsr") ? NC_UPSCALE_SGSR : NC_UPSCALE_BILINEAR;
        } else if (!strncmp(arg, "width=", 6)) {
            const int w = atoi(arg + 6);
            if (w >= 160) {
                win_w = w;
            }
        } else if (!strncmp(arg, "height=", 7)) {
            const int h = atoi(arg + 7);
            if (h >= 120) {
                win_h = h;
            }
        } else if (!strncmp(arg, "fullscreen=", 11)) {
            fullscreen = atoi(arg + 11) != 0;
        } else if (!strncmp(arg, "mute=", 5)) {
            start_mute = atoi(arg + 5) != 0;
        } else if (!strncmp(arg, "autoclose=", 10)) {
            autoclose_ms = strtoull(arg + 10, NULL, 10);
        } else if (!strncmp(arg, "frames=", 7)) {
            stop_frames = strtoull(arg + 7, NULL, 10);
        } else {
            fprintf(stderr, "haku-based-mac: 未知参数 %s\n", arg);
            if (g_disc_fd >= 0) {
                close(g_disc_fd);
            }
            return 2;
        }
    }

    make_hdd(hdd);
    nc_io_set_hdd_root(hdd);
    setenv("HAKU_BASED_MAC_HLE_MODE", "replace", 0);

    char base_parent[PATH_MAX];
    compute_parent_dir(hdd, base_parent, sizeof(base_parent));
    char hle_dir[PATH_MAX], state_dir[PATH_MAX];
    snprintf(hle_dir, sizeof(hle_dir), "%s/hle", base_parent);
    snprintf(state_dir, sizeof(state_dir), "%s/states", base_parent);
    snprintf(g_quicksave_path, sizeof(g_quicksave_path), "%s/quicksave.hxs", state_dir);
    mkdir_p(hle_dir);
    mkdir_p(state_dir);
    setenv("HAKU_BASED_MAC_NATIVE_BASE", hle_dir, 0);
    if (g_has_game) {
        char log_path[PATH_MAX];
        snprintf(log_path, sizeof(log_path), "%s/haku-based-mac.log", base_parent);
        nc_log_open_file(log_path);
    }

    /* 金手指：定位内置/用户目录，游戏模式下载入配置并把启用项交给核心（必须在核心引导之前） */
    {
        char exe_real[PATH_MAX];
        current_exe_path(exe_real, sizeof(exe_real));
        nc_mac_cheats_init(base_parent, exe_real, cli_cheats_dir);
        if (g_has_game && g_disc_fd >= 0) {
            nc_mac_cheats_prepare_boot(g_disc_fd, cli_xcheats, n_cli_xcheats, cli_cheats, n_cli_cheats,
                                       cli_has_mods);
        }
    }

    nc_options_apply(&opt);
    nc_present_set_aspect(g_cur_aspect);
    nc_present_set_fxaa(g_cur_fxaa);
    nc_present_set_upscale(g_cur_upscale);
    nc_present_set_widescreen(opt.video >= 0 && (opt.video & NC_VIDEO_WIDESCREEN));

    nc_log("haku-based-mac-app", "macOS 桌面前端启动: mode=%s disc=%s hdd=%s window=%dx%d aspect=%s fxaa=%d upscale=%s",
           g_has_game ? "game" : "idle", disc, hdd, win_w, win_h, aspect_label(g_cur_aspect), g_cur_fxaa,
           g_cur_upscale == NC_UPSCALE_SGSR ? "sgsr" : "bilinear");

    if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMEPAD)) {
        fprintf(stderr, "haku-based-mac: SDL_Init 失败: %s\n", SDL_GetError());
        if (g_disc_fd >= 0) {
            close(g_disc_fd);
        }
        return 1;
    }

    const SDL_WindowFlags wflags = SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY |
                                   (g_has_game ? SDL_WINDOW_METAL : 0) |
                                   (fullscreen ? SDL_WINDOW_FULLSCREEN : 0);
    SDL_Window *win = SDL_CreateWindow(g_has_game ? "haku-based-mac" : "haku-based-mac | 等待加载游戏镜像", win_w, win_h, wflags);
    if (!win) {
        char detail[512];
        snprintf(detail, sizeof(detail), "SDL_CreateWindow 失败：%s", SDL_GetError());
        fprintf(stderr, "haku-based-mac: %s\n", detail);
        if (!autoclose_ms && !stop_frames) {
            nc_mac_show_error("无法创建桌面窗口", detail);
        }
        SDL_Quit();
        if (g_disc_fd >= 0) {
            close(g_disc_fd);
        }
        return 1;
    }

    SDL_MetalView metal_view = NULL;
    void *metal_layer = NULL;
    if (g_has_game) {
        metal_view = SDL_Metal_CreateView(win);
        metal_layer = metal_view ? SDL_Metal_GetLayer(metal_view) : NULL;
        if (!metal_view || !metal_layer) {
            char detail[512];
            snprintf(detail, sizeof(detail), "无法初始化 CAMetalLayer：%s", SDL_GetError());
            fprintf(stderr, "haku-based-mac: %s\n", detail);
            if (!autoclose_ms && !stop_frames) {
                nc_mac_show_error("无法初始化 Metal 视图", detail);
            }
            if (metal_view) {
                SDL_Metal_DestroyView(metal_view);
            }
            SDL_DestroyWindow(win);
            SDL_Quit();
            if (g_disc_fd >= 0) {
                close(g_disc_fd);
            }
            return 1;
        }
    } else {
        void *nswin = SDL_GetPointerProperty(SDL_GetWindowProperties(win),
                                             SDL_PROP_WINDOW_COCOA_WINDOW_POINTER, NULL);
        nc_mac_attach_idle_view(nswin);
    }

    g_cur_muted = start_mute;
    if (g_cur_muted) {
        nc_audio_set_paused(true);
    }

    /* 挂载 macOS 原生顶部菜单栏并同步当前状态 */
    {
        NcMacMenuState mst = {
            .has_game = g_has_game,
            .paused = g_cur_paused,
            .muted = g_cur_muted,
            .aspect = g_cur_aspect,
            .fxaa = g_cur_fxaa,
            .upscale = g_cur_upscale,
            .fullscreen = fullscreen,
            .has_quicksave = access(g_quicksave_path, F_OK) == 0,
            .cheats_enabled = nc_mac_cheats_enabled_count(),
            .cheats_available = nc_mac_cheats_item_count(),
            .data_dir = base_parent,
        };
        nc_mac_menu_init(&mst);
    }

    if (g_has_game) {
        if (!nc_present_init()) {
            if (!autoclose_ms && !stop_frames) {
                nc_mac_show_error("画面呈现器初始化失败", "无法启用 HLE GPU 显示输出，请检查日志输出。");
            }
            SDL_Metal_DestroyView(metal_view);
            SDL_DestroyWindow(win);
            SDL_Quit();
            return 1;
        }
        nc_vsync_start();
        install_signal_handlers();

        /* 枚举当前已连接的物理手柄，并同步给 USB OHCI 控制器 */
        int pad_count = 0;
        SDL_JoystickID *init_pads = SDL_GetGamepads(&pad_count);
        if (init_pads) {
            for (int i = 0; i < pad_count; i++) {
                attach_gamepad(init_pads[i]);
            }
            SDL_free(init_pads);
        }
        sync_ohci_pad_mask();

        pthread_attr_t attr;
        pthread_attr_init(&attr);
        pthread_attr_setstacksize(&attr, 16u << 20);
        pthread_t core_th;
        if (pthread_create(&core_th, &attr, core_thread, NULL) != 0) {
            fprintf(stderr, "haku-based-mac: 无法创建核心线程\n");
            pthread_attr_destroy(&attr);
            nc_vsync_stop();
            nc_present_drop();
            SDL_Metal_DestroyView(metal_view);
            SDL_DestroyWindow(win);
            SDL_Quit();
            return 1;
        }
        pthread_attr_destroy(&attr);
    }

    const uint64_t t_start_ms = mono_ms();
    uint64_t last_title_ms = 0;
    uint64_t presented_loops = 0;
    int exit_code = 0;
    bool quit = false;
    bool fatal_logged = false;
    bool reexec = false;
    bool reexec_dash = false;
    char reexec_disc[PATH_MAX] = "";
    char reexec_state[PATH_MAX] = "";
    char err_title[128] = "";
    char err_detail[512] = "";

    while (!quit && !g_sig_quit) {
        SDL_Event ev;
        while (SDL_PollEvent(&ev)) {
            switch (ev.type) {
            case SDL_EVENT_QUIT:
            case SDL_EVENT_WINDOW_CLOSE_REQUESTED:
                quit = true;
                break;
            case SDL_EVENT_DROP_FILE:
                /* 支持直接将 .iso / .xiso 镜像拖放进窗口启动 */
                if (ev.drop.data && ev.drop.data[0]) {
                    snprintf(reexec_disc, sizeof(reexec_disc), "%s", ev.drop.data);
                    reexec = true;
                    quit = true;
                }
                break;
            case SDL_EVENT_GAMEPAD_ADDED:
                attach_gamepad(ev.gdevice.which);
                break;
            case SDL_EVENT_GAMEPAD_REMOVED:
                detach_gamepad(ev.gdevice.which);
                break;
            case SDL_EVENT_KEY_DOWN: {
                if (ev.key.repeat) {
                    break;
                }
                const SDL_Keycode kc = ev.key.key;
                if (kc == SDLK_ESCAPE) {
                    quit = true;
                } else if (kc == SDLK_F1) {
                    g_cur_paused = !g_cur_paused;
                    nc_kernel_set_paused(&g_core.kernel, g_cur_paused);
                    nc_audio_set_paused(g_cur_paused || g_cur_muted);
                    nc_log("haku-based-mac-app", "模拟状态: %s", g_cur_paused ? "已暂停" : "已恢复");
                    sync_menu_state(fullscreen, base_parent);
                } else if (kc == SDLK_F2) {
                    g_cur_muted = !g_cur_muted;
                    nc_audio_set_paused(g_cur_paused || g_cur_muted);
                    nc_log("haku-based-mac-app", "音频静音: %s", g_cur_muted ? "开启" : "关闭");
                    sync_menu_state(fullscreen, base_parent);
                } else if (kc == SDLK_F5) {
                    trigger_quicksave();
                } else if (kc == SDLK_F6) {
                    g_cur_aspect = (g_cur_aspect + 1) % 4;
                    nc_present_set_aspect(g_cur_aspect);
                    nc_log("haku-based-mac-app", "显示比例切换: %s", aspect_label(g_cur_aspect));
                    sync_menu_state(fullscreen, base_parent);
                } else if (kc == SDLK_F7) {
                    g_cur_fxaa = !g_cur_fxaa;
                    nc_present_set_fxaa(g_cur_fxaa);
                    nc_log("haku-based-mac-app", "FXAA 抗锯齿: %s", g_cur_fxaa ? "开启" : "关闭");
                    sync_menu_state(fullscreen, base_parent);
                } else if (kc == SDLK_F8) {
                    g_cur_upscale = (g_cur_upscale == NC_UPSCALE_BILINEAR) ? NC_UPSCALE_SGSR : NC_UPSCALE_BILINEAR;
                    nc_present_set_upscale(g_cur_upscale);
                    nc_log("haku-based-mac-app", "画面上采样切换: %s",
                           g_cur_upscale == NC_UPSCALE_SGSR ? "SGSR" : "Bilinear");
                    sync_menu_state(fullscreen, base_parent);
                } else if (kc == SDLK_F11) {
                    fullscreen = !fullscreen;
                    SDL_SetWindowFullscreen(win, fullscreen);
                    sync_menu_state(fullscreen, base_parent);
                }
                break;
            }
            default:
                break;
            }
        }

        /* 响应用户在 macOS 原生顶部菜单栏点击的命令 */
        NcMacMenuAction mact = NC_MENU_NONE;
        char mpath[PATH_MAX] = "";
        while (nc_mac_menu_poll(&mact, mpath, sizeof(mpath))) {
            switch (mact) {
            case NC_MENU_OPEN_ISO:
                if (mpath[0]) {
                    snprintf(reexec_disc, sizeof(reexec_disc), "%s", mpath);
                    reexec = true;
                    quit = true;
                }
                break;
            case NC_MENU_OPEN_STATE:
                if (mpath[0]) {
                    snprintf(reexec_disc, sizeof(reexec_disc), "%s", disc);
                    snprintf(reexec_state, sizeof(reexec_state), "%s", mpath);
                    reexec_dash = is_dash;
                    reexec = true;
                    quit = true;
                }
                break;
            case NC_MENU_QUICKLOAD:
                if (access(g_quicksave_path, F_OK) == 0) {
                    snprintf(reexec_disc, sizeof(reexec_disc), "%s", disc);
                    snprintf(reexec_state, sizeof(reexec_state), "%s", g_quicksave_path);
                    reexec_dash = is_dash;
                    reexec = true;
                    quit = true;
                } else {
                    nc_mac_show_error("未找到快速存档", "当前还没有快速存档，请先使用 F5 或 Cmd+S 创建存档。");
                }
                break;
            case NC_MENU_RESTART:
                snprintf(reexec_disc, sizeof(reexec_disc), "%s", disc);
                reexec_dash = is_dash;
                reexec = true;
                quit = true;
                break;
            case NC_MENU_DASHBOARD:
                snprintf(reexec_disc, sizeof(reexec_disc), "dash");
                reexec_dash = true;
                reexec = true;
                quit = true;
                break;
            case NC_MENU_TOGGLE_PAUSE:
                g_cur_paused = !g_cur_paused;
                nc_kernel_set_paused(&g_core.kernel, g_cur_paused);
                nc_audio_set_paused(g_cur_paused || g_cur_muted);
                nc_log("haku-based-mac-app", "模拟状态: %s", g_cur_paused ? "已暂停" : "已恢复");
                sync_menu_state(fullscreen, base_parent);
                break;
            case NC_MENU_TOGGLE_MUTE:
                g_cur_muted = !g_cur_muted;
                nc_audio_set_paused(g_cur_paused || g_cur_muted);
                nc_log("haku-based-mac-app", "音频静音: %s", g_cur_muted ? "开启" : "关闭");
                sync_menu_state(fullscreen, base_parent);
                break;
            case NC_MENU_QUICKSAVE:
                trigger_quicksave();
                break;
            case NC_MENU_ASPECT_AUTO:
            case NC_MENU_ASPECT_4_3:
            case NC_MENU_ASPECT_16_9:
            case NC_MENU_ASPECT_STRETCH:
                g_cur_aspect = (mact == NC_MENU_ASPECT_4_3) ? NC_ASPECT_4_3
                             : (mact == NC_MENU_ASPECT_16_9) ? NC_ASPECT_16_9
                             : (mact == NC_MENU_ASPECT_STRETCH) ? NC_ASPECT_STRETCH
                                                                : NC_ASPECT_AUTO;
                nc_present_set_aspect(g_cur_aspect);
                nc_log("haku-based-mac-app", "显示比例切换: %s", aspect_label(g_cur_aspect));
                sync_menu_state(fullscreen, base_parent);
                break;
            case NC_MENU_TOGGLE_FXAA:
                g_cur_fxaa = !g_cur_fxaa;
                nc_present_set_fxaa(g_cur_fxaa);
                nc_log("haku-based-mac-app", "FXAA 抗锯齿: %s", g_cur_fxaa ? "开启" : "关闭");
                sync_menu_state(fullscreen, base_parent);
                break;
            case NC_MENU_UPSCALE_BILINEAR:
                g_cur_upscale = NC_UPSCALE_BILINEAR;
                nc_present_set_upscale(g_cur_upscale);
                nc_log("haku-based-mac-app", "画面上采样切换: Bilinear");
                sync_menu_state(fullscreen, base_parent);
                break;
            case NC_MENU_UPSCALE_SGSR:
                g_cur_upscale = NC_UPSCALE_SGSR;
                nc_present_set_upscale(g_cur_upscale);
                nc_log("haku-based-mac-app", "画面上采样切换: SGSR");
                sync_menu_state(fullscreen, base_parent);
                break;
            case NC_MENU_TOGGLE_FULLSCREEN:
                fullscreen = !fullscreen;
                SDL_SetWindowFullscreen(win, fullscreen);
                sync_menu_state(fullscreen, base_parent);
                break;
            case NC_MENU_QUIT:
                quit = true;
                break;
            default:
                break;
            }
        }

        if (g_has_game) {
            /* 收集 4 个玩家的物理手柄与 Player 1 键盘状态并写入 USB 手柄状态 */
            NcPadState kbd;
            read_keyboard(&kbd);
            for (unsigned p = 0; p < 4; p++) {
                NcPadState s = {0};
                if (p == 0) {
                    merge_pad(&s, &kbd);
                }
                if (g_pads[p]) {
                    read_gamepad(g_pads[p], &s);
                }
                nc_pad_set(p, &s);

                uint16_t rl = 0, rr = 0;
                nc_pad_rumble(p, &rl, &rr);
                if (g_pads[p] && (rl != g_rumble_l[p] || rr != g_rumble_r[p])) {
                    SDL_RumbleGamepad(g_pads[p], rl, rr, (rl || rr) ? 1000 : 0);
                    g_rumble_l[p] = rl;
                    g_rumble_r[p] = rr;
                }
            }

            /* 查询窗口实际 Backing Pixel 尺寸并呈帧到 CAMetalLayer */
            const SDL_WindowFlags cur_flags = SDL_GetWindowFlags(win);
            int pw = 0, ph = 0;
            SDL_GetWindowSizeInPixels(win, &pw, &ph);
            if ((cur_flags & SDL_WINDOW_MINIMIZED) || pw <= 0 || ph <= 0) {
                SDL_Delay(16);
            } else {
                HleMacWindow mac_win = {
                    .metal_layer = metal_layer,
                    .width = (uint32_t)pw,
                    .height = (uint32_t)ph,
                };
                if (nc_present_frame(&mac_win)) {
                    presented_loops++;
                } else {
                    SDL_Delay(8);
                }
            }

            /* 检查核心状态与自动退出条件 */
            const int cstate = SDL_GetAtomicInt(&g_core_state);
            if (cstate < 0) {
                const char *fatal_msg = nc_hle_fatal();
                const int fatal_kind = nc_hle_fatal_kind();
                if (!fatal_logged && fatal_msg) {
                    fatal_logged = true;
                    nc_log("haku-based-mac-app", "致命错误 (kind=%d): %s", fatal_kind, fatal_msg);
                }
                if (SDL_GetAtomicInt(&g_boot_failed)) {
                    exit_code = fatal_kind == NC_FATAL_STATE ? 8 : 1;
                    if (!err_title[0]) {
                        snprintf(err_title, sizeof(err_title), "%s", fatal_title_for_kind(fatal_kind));
                        snprintf(err_detail, sizeof(err_detail),
                                 "%s\n\n请确认选择的镜像为初代 Xbox XDVDFS (.iso / .xiso)，或存档与当前镜像匹配。",
                                 fatal_msg ? fatal_msg : "核心引导失败。");
                    }
                    quit = true;
                } else if (!autoclose_ms && !stop_frames) {
                    exit_code = g_core.kernel.stop ? 7 : 0;
                    if (!err_title[0] && (fatal_msg || g_core.kernel.stop)) {
                        snprintf(err_title, sizeof(err_title), "%s",
                                 fatal_msg ? fatal_title_for_kind(fatal_kind) : "模拟意外停止");
                        snprintf(err_detail, sizeof(err_detail), "%s",
                                 fatal_msg ? fatal_msg : "Guest 触发未处理异常或 BugCheck，详情请查看运行日志。");
                    }
                    quit = true;
                }
            }
        } else {
            SDL_Delay(16);
        }

        const uint64_t now = mono_ms();
        if (stop_frames && presented_loops >= stop_frames) {
            quit = true;
        }
        if (autoclose_ms && (now - t_start_ms) >= autoclose_ms) {
            quit = true;
        }

        /* 每 500ms 更新一次桌面窗口标题 */
        if (now - last_title_ms >= 500ull) {
            last_title_ms = now;
            if (g_has_game) {
                float fps = 0.0f, avg_ms = 0.0f, last_ms = 0.0f;
                nc_present_stats(&fps, &avg_ms, &last_ms);
                char save_note[128] = "";
                pthread_mutex_lock(&g_save_msg_mu);
                if (g_save_msg[0] && now <= g_save_msg_until_ms) {
                    snprintf(save_note, sizeof(save_note), " [%s]", g_save_msg);
                } else {
                    g_save_msg[0] = 0;
                }
                pthread_mutex_unlock(&g_save_msg_mu);
                char title[256];
                snprintf(title, sizeof(title),
                         "haku-based-mac | %.1f FPS (%.1f ms) | %s | %s%s%s%s%s%s",
                         fps, avg_ms, aspect_label(g_cur_aspect),
                         g_cur_upscale == NC_UPSCALE_SGSR ? "SGSR" : "Bilinear",
                         g_cur_fxaa ? "+FXAA" : "",
                         g_cur_paused ? " [PAUSED]" : "",
                         g_cur_muted ? " [MUTE]" : "",
                         nc_mac_cheats_enabled_count() > 0 ? " [CHEATS]" : "",
                         save_note);
                SDL_SetWindowTitle(win, title);
            } else {
                char title[128];
                snprintf(title, sizeof(title), "haku-based-mac | 等待加载游戏镜像%s", g_cur_muted ? " [MUTE]" : "");
                SDL_SetWindowTitle(win, title);
            }
            sync_menu_state(fullscreen, base_parent);
        }
    }

    /* 严格按资源依赖反序释放：VSync -> 音频 -> 核心暂停 -> Swapchain/Surface -> 手柄 -> MetalView/Window */
    if (g_has_game) {
        nc_vsync_stop();
        nc_audio_set_paused(true);
        if (SDL_GetAtomicInt(&g_core_state) == 1) {
            nc_kernel_set_paused(&g_core.kernel, true);
        }
        nc_present_drop();
    }
    for (unsigned i = 0; i < 4; i++) {
        if (g_pads[i]) {
            SDL_CloseGamepad(g_pads[i]);
            g_pads[i] = NULL;
        }
    }
    if (metal_view) {
        SDL_Metal_DestroyView(metal_view);
    }
    SDL_DestroyWindow(win);
    if (err_title[0] && !reexec && !autoclose_ms && !stop_frames) {
        nc_mac_show_error(err_title, err_detail);
    }
    SDL_Quit();

    nc_log("haku-based-mac-app",
           "macOS 桌面前端退出: present_loops=%llu vsync_ticks=%llu swaps=%llu rc=%d",
           (unsigned long long)presented_loops,
           (unsigned long long)nc_vsync_count(),
           (unsigned long long)hle_back_swap_count(),
           exit_code);
    if (reexec) {
        char exe[PATH_MAX] = "";
        uint32_t exe_sz = sizeof(exe);
        if (_NSGetExecutablePath(exe, &exe_sz) != 0) {
            snprintf(exe, sizeof(exe), "%s", argv[0]);
        }
        char opt_hdd[PATH_MAX + 8], opt_asp[32], opt_fxaa[16], opt_up[32], opt_mute[16], opt_fs[24];
        char opt_state[PATH_MAX + 16], opt_cheats[PATH_MAX + 16];
        snprintf(opt_hdd, sizeof(opt_hdd), "hdd=%s", hdd);
        snprintf(opt_asp, sizeof(opt_asp), "aspect=%s", aspect_arg(g_cur_aspect));
        snprintf(opt_fxaa, sizeof(opt_fxaa), "fxaa=%d", g_cur_fxaa ? 1 : 0);
        snprintf(opt_up, sizeof(opt_up), "upscale=%s", g_cur_upscale == NC_UPSCALE_SGSR ? "sgsr" : "bilinear");
        snprintf(opt_mute, sizeof(opt_mute), "mute=%d", g_cur_muted ? 1 : 0);
        snprintf(opt_fs, sizeof(opt_fs), "fullscreen=%d", fullscreen ? 1 : 0);
        char *new_argv[16];
        int ac = 0;
        new_argv[ac++] = exe;
        new_argv[ac++] = reexec_disc;
        new_argv[ac++] = opt_hdd;
        new_argv[ac++] = opt_asp;
        new_argv[ac++] = opt_fxaa;
        new_argv[ac++] = opt_up;
        new_argv[ac++] = opt_mute;
        new_argv[ac++] = opt_fs;
        if (reexec_dash && strcmp(reexec_disc, "dash") != 0) {
            new_argv[ac++] = "dash";
        }
        if (reexec_state[0]) {
            snprintf(opt_state, sizeof(opt_state), "loadstate=%s", reexec_state);
            new_argv[ac++] = opt_state;
        }
        if (cli_cheats_dir) {
            snprintf(opt_cheats, sizeof(opt_cheats), "cheats_dir=%s", cli_cheats_dir);
            new_argv[ac++] = opt_cheats;
        }
        new_argv[ac] = NULL;
        execv(exe, new_argv);
        char detail[512];
        snprintf(detail, sizeof(detail), "execv(%s) 失败：%s", exe, strerror(errno));
        fprintf(stderr, "haku-based-mac: %s\n", detail);
        nc_mac_show_error("重启模拟器失败", detail);
        _exit(1);
    }
    _exit(exit_code);
}
