/*
 * haku-based-mac 原生核心 — 原版 Xbox 金手指文件运行期挂载器（xcheat.h）。
 *
 * 控制台加载器会在游戏入口前以 EDX/EBP 指向金手指基址的方式调用 Trainer 入口，
 * 本模块分配连续内存、填入 .xbtf 所需辅助机器码，并生成启动桩代码在执行完
 * 金手指后跳转到原始游戏入口。
 */
#include "native/core/xcheat.h"
#include "native/core/nc.h"
#include "native/core/vm.h"
#include "native/core/xcheat_toys.h"
#include "native/kernel/kernel.h"

#include <stdio.h>
#include <string.h>

static uint32_t rd32(const uint8_t *p)
{
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static void wr32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16);
    p[3] = (uint8_t)(v >> 24);
}

#define MAX_RUN      8              /* 单次运行最多挂载的金手指文件数 */
#define KERNEL_STORE 0x8000000Cu    /* 控制台加载器记录块首地址的内核共享位置 */

static char g_paths[MAX_RUN][1024], g_states_of[MAX_RUN][NC_XCHEAT_MAX_OPTS + 1];
static int g_nrun;
static char g_path[1024], g_states[NC_XCHEAT_MAX_OPTS + 1];

void nc_xcheat_reset(void)
{
    g_nrun = 0;
}

void nc_xcheat_set(const char *path, const char *states)
{
    if (!path || !path[0] || g_nrun >= MAX_RUN) {
        return;
    }
    for (int i = 0; i < g_nrun; i++) {
        if (!strcmp(g_paths[i], path)) {
            /* 同路径多次指定以首次为准，同时允许刷新开关串 */
            snprintf(g_states_of[i], sizeof(g_states_of[0]), "%s", states ? states : "");
            return;
        }
    }
    snprintf(g_paths[g_nrun], sizeof(g_paths[0]), "%s", path);
    snprintf(g_states_of[g_nrun], sizeof(g_states_of[0]), "%s", states ? states : "");
    g_nrun++;
}

static uint32_t install_one(struct NcKernel *k, struct NcVm *vm, uint32_t entry, uint32_t title_id)
{
    NcXCheat x;
    if (!nc_xcheat_load(g_path, &x)) {
        nc_log("haku-based-mac-native", "cheats: 无法读取金手指文件 %s", g_path);
        return entry;
    }
    if (!nc_xcheat_for_title(&x, title_id)) {
        nc_log("haku-based-mac-native", "cheats: %s 适配 Title ID %08x/%08x/%08x，与当前 %08x 不符", g_path,
               x.title_ids[0], x.title_ids[1], x.title_ids[2], title_id);
        nc_xcheat_free(&x);
        return entry;
    }
    /* 按传入状态串覆盖选项开关（超出状态串长度的部分保留文件默认值） */
    int on = 0;
    for (int i = 0; i < x.nopts && x.opts_off + (uint32_t)i < x.size; i++) {
        if (g_states[i]) {
            x.data[x.opts_off + (uint32_t)i] = g_states[i] == '1';
        }
        on += x.data[x.opts_off + (uint32_t)i] != 0;
    }
    /* 内存块布局：加载器头部（+2 处存基址，供辅助代码经 KERNEL_STORE 读取）+ 金手指主体 + 辅助代码 + 启动桩 */
    static const uint8_t lcd_clear[] = {0xC3}, lcd_write[] = {0xC2, 0x08, 0x00};
    const uint32_t helpers = sizeof(k_sm_bus) + sizeof(k_patch_it_toy) + sizeof(k_hookit_toy) +
                             sizeof(k_igk_main_toy) + sizeof(k_hook_igk_toy) + sizeof(lcd_clear) +
                             sizeof(lcd_write);
    const uint32_t total = 8 + x.size + helpers + 32;
    const uint32_t va = nc_mm_contig_alloc(k, (total + NC_PAGE - 1) & ~(NC_PAGE - 1));
    uint8_t *h = va ? nc_vm_host(vm, va) : NULL;
    if (!h) {
        nc_log("haku-based-mac-native", "cheats: 没有足够连续内存装载 %s", g_path);
        nc_xcheat_free(&x);
        return entry;
    }
    memset(h, 0xFF, total);
    const uint32_t base = va + 8;
    h[0] = 0x60; /* pushad; mov edx, base */
    h[1] = 0xBA;
    wr32(h + 2, base);
    memcpy(h + 8, x.data, x.size);
    uint8_t *t = h + 8;
    uint32_t at = base + x.size;
#define PUT(bytes, n) (memcpy(h + (at - va), (bytes), (n)), at += (uint32_t)(n), at - (uint32_t)(n))
    const uint32_t entry_off = rd32(t + 0x1A) ? rd32(t + 0x1A) : rd32(t + 0x16);
    if (x.xbtf && rd32(t + 0x1A)) {
        const uint32_t table = rd32(t + 0x16);
        if (table + 24 <= x.size) {
            uint8_t *slot = t + table;
            const uint32_t smbus = PUT(k_sm_bus, sizeof(k_sm_bus));
            const uint32_t patch = PUT(k_patch_it_toy, sizeof(k_patch_it_toy));
            const uint32_t hook = PUT(k_hookit_toy, sizeof(k_hookit_toy));
            const uint32_t igk = PUT(k_igk_main_toy, sizeof(k_igk_main_toy));
            const uint32_t hook_igk = PUT(k_hook_igk_toy, sizeof(k_hook_igk_toy));
            wr32(h + (hook_igk - va) + 5, igk); /* 填充游戏内按键表基址 */
            const uint32_t clear = PUT(lcd_clear, sizeof(lcd_clear));
            const uint32_t write = PUT(lcd_write, sizeof(lcd_write));
            const uint32_t fill[6] = {smbus, patch, hook, hook_igk, clear, write};
            for (int i = 0; i < 6; i++) {
                if (!rd32(slot + 4 * i)) {
                    wr32(slot + 4 * i, fill[i]);
                }
            }
        }
    }
    /* 启动桩：pushad; mov edx, base; mov ebp, edx; mov ecx, cheat_entry; call ecx; popad; mov eax, entry; jmp eax */
    uint8_t stub[24];
    unsigned n = 0;
    stub[n++] = 0x60;
    stub[n++] = 0xBA;
    wr32(stub + n, base);
    n += 4;
    stub[n++] = 0x8B;
    stub[n++] = 0xEA;
    stub[n++] = 0xB9;
    wr32(stub + n, base + entry_off);
    n += 4;
    stub[n++] = 0xFF;
    stub[n++] = 0xD1;
    stub[n++] = 0x61;
    stub[n++] = 0xB8;
    wr32(stub + n, entry);
    n += 4;
    stub[n++] = 0xFF;
    stub[n++] = 0xE0;
    const uint32_t start = PUT(stub, n);
#undef PUT
    if (nc_vm_phys(vm, KERNEL_STORE) != UINT32_MAX) {
        uint8_t *store = nc_vm_host(vm, KERNEL_STORE);
        if (store) {
            wr32(store, va);
        }
    }
    nc_log("haku-based-mac-native", "cheats: 已装载 %s (%s), 启用 %d/%d 项, 基址 %08x", g_path, x.name, on, x.nopts,
           base);
    nc_xcheat_free(&x);
    return start;
}

uint32_t nc_xcheat_install(struct NcKernel *k, struct NcVm *vm, uint32_t entry, uint32_t title_id)
{
    /* 从后向前串接启动桩，确保列表靠前的金手指最先运行 */
    for (int i = g_nrun - 1; i >= 0; i--) {
        snprintf(g_path, sizeof(g_path), "%s", g_paths[i]);
        snprintf(g_states, sizeof(g_states), "%s", g_states_of[i]);
        entry = install_one(k, vm, entry, title_id);
    }
    return entry;
}
