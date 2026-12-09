/*
 * haku-based-mac macOS M1 冒烟验证程序：
 * 1. 验证跨平台线程同步原语（HleSem / HleCond / nc_sleep_until_mono / nc_tid）；
 * 2. 验证 64 MiB 匿名共享内存创建及多虚拟地址别名映射读写一致性；
 * 3. 验证通过 MoltenVK 初始化 HLE Vulkan 后端并满足 Floor 能力基线。
 */
#include "native/app/app.h"
#include "native/compat/platform.h"
#include "native/compat/sigctx.h"
#include "native/core/nc.h"
#include "native/core/vm.h"
#include "native/core/mmio.h"
#include "native/cpu/cpu.h"
#include "native/dev/dev.h"
#include "native/dev/usb.h"
#include "native/hle/hle_native.h"
#include "hw/xbox/hle/host.h"
#include "hw/xbox/hle/mem/barrier.h"
#include "hw/xbox/hle/mem/guestmem.h"
#include "hw/xbox/hle/util/thread.h"
#include "hw/xbox/hle/vk/vkdev.h"

#include <assert.h>
#include <math.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>

void nc_hle_dirty_init(NcVm *vm);
bool nc_hle_dirty_fault(const siginfo_t *info, void *ucontext);
void nc_audio_set_paused(bool on);

/* ---- M1 阶段不含 FEXCore，提供 cpu.h 的最小链接桩 ---- */
#ifndef HAKU_BASED_MAC_WITH_FEX
void nc_context_export(const NcCpuContext *c, NcCpuState *s) { (void)c; memset(s, 0, sizeof(*s)); }
void nc_context_import(NcCpuContext *c, const NcCpuState *s) { (void)s; memset(c, 0, sizeof(*c)); }
void nc_frame_save(const NcFrame *f, NcCpuContext *c) { (void)f; memset(c, 0, sizeof(*c)); }
void nc_frame_load(NcFrame *f, const NcCpuContext *c) { (void)f; (void)c; }
uint32_t nc_frame_gpr(const NcFrame *f, int reg) { (void)f; (void)reg; return 0; }
void nc_frame_set_gpr(NcFrame *f, int reg, uint32_t v) { (void)f; (void)reg; (void)v; }
uint32_t nc_frame_eip(const NcFrame *f) { (void)f; return 0; }
void nc_frame_set_eip(NcFrame *f, uint32_t eip) { (void)f; (void)eip; }
bool nc_frame_if(const NcFrame *f) { (void)f; return false; }
void nc_frame_set_if(NcFrame *f, bool on) { (void)f; (void)on; }
NcCpu *nc_cpu_create(const NcCpuConfig *cfg, uint32_t fs_base) { (void)cfg; (void)fs_base; return NULL; }
void nc_context_init(NcCpu *cpu, NcCpuContext *c, uint32_t eip, uint32_t esp)
{
    (void)cpu; (void)eip; (void)esp; memset(c, 0, sizeof(*c));
}
void nc_context_set_gpr(NcCpuContext *c, int reg, uint32_t v) { (void)c; (void)reg; (void)v; }
uint32_t nc_context_gpr(const NcCpuContext *c, int reg) { (void)c; (void)reg; return 0; }
uint32_t nc_context_eip(const NcCpuContext *c) { (void)c; return 0; }
void nc_context_set_eip(NcCpuContext *c, uint32_t eip) { (void)c; (void)eip; }
void nc_cpu_run(NcCpu *cpu, const NcCpuContext *c) { (void)cpu; (void)c; }
void nc_cpu_invalidate(NcCpu *cpu, uint32_t va, uint32_t len) { (void)cpu; (void)va; (void)len; }
bool nc_cpu_x87_single_check(NcCpu *cpu) { (void)cpu; return false; }
void nc_cpu_request_interrupt(NcCpu *cpu) { (void)cpu; }
void nc_cpu_cycle_offset_add(NcCpu *cpu, uint64_t ticks) { (void)cpu; (void)ticks; }
uint64_t nc_cpu_host_cycles(void) { return 0; }
uint64_t nc_cpu_guest_cycles(NcCpu *cpu) { (void)cpu; return 0; }
void nc_cpu_guest_cycles_set(NcCpu *cpu, uint64_t ticks) { (void)cpu; (void)ticks; }
bool nc_cpu_x87_single(NcCpu *cpu) { (void)cpu; return false; }
void nc_cpu_x87_single_restore(NcCpu *cpu) { (void)cpu; }
void nc_frame_clear_interrupt(NcFrame *f) { (void)f; }
void nc_frame_bypass_hook(NcFrame *f) { (void)f; }
uint16_t nc_frame_cs(const NcFrame *f) { (void)f; return 0; }
uint32_t nc_frame_eflags(NcFrame *f) { (void)f; return 0; }
void nc_frame_set_eflags(NcFrame *f, uint32_t eflags) { (void)f; (void)eflags; }
uint64_t *nc_frame_regs(NcFrame *f) { (void)f; return NULL; }
uint64_t *nc_frame_rip(NcFrame *f) { (void)f; return NULL; }
uint32_t nc_cpu_guest_eip_at(NcCpu *cpu, uintptr_t host_pc) { (void)cpu; (void)host_pc; return 0; }
bool nc_cpu_sample_pc(NcCpu *cpu, uintptr_t host_pc, uint32_t *eip)
{
    (void)cpu; (void)host_pc; *eip = 0; return false;
}
NcFrame *nc_cpu_fault_frame(NcCpu *cpu, void *ucontext) { (void)cpu; (void)ucontext; return NULL; }
void nc_cpu_fault_resume(NcCpu *cpu, void *ucontext) { (void)cpu; (void)ucontext; }
bool nc_cpu_fault_is_write(const void *ucontext) { (void)ucontext; return false; }
bool nc_cpu_unaligned_fault(NcCpu *cpu, int code, void *ucontext) { (void)cpu; (void)code; (void)ucontext; return false; }
bool nc_cpu_callret_fault(NcCpu *cpu, uintptr_t fault_addr, void *ucontext)
{
    (void)cpu; (void)fault_addr; (void)ucontext; return false;
}
#else

/* ---- M2 阶段接入真实 FEXCore：验证 x86 32-bit JIT 编译执行、SysOp 回调、CallRet 栈、RDTSC、x18 保留及缓存失效 ---- */
typedef struct JitSmokeState {
    uint32_t stage1_eax;
    uint32_t stage2_eax;
    uint32_t hits;
} JitSmokeState;

static bool jit_smoke_sysop(void *opaque, NcFrame *f, enum NcSysOp op, unsigned size)
{
    JitSmokeState *st = (JitSmokeState *)opaque;
    if (op != NC_SYSOP_INT || size != 2) {
        fprintf(stderr, "FAIL: 未预期的 sysop=%d size=%u eip=0x%08x\n",
                (int)op, size, nc_frame_eip(f));
        return false;
    }
    st->hits++;
    if (st->hits == 1) {
        st->stage1_eax = nc_frame_gpr(f, NC_EAX);
        /* 第一次 INT 0x3F 传入 eax=0x1337BEEF 并推进 EIP 返回 JIT 继续执行 RDTSC + ADD */
        nc_frame_set_gpr(f, NC_EAX, 0x1337BEEFu);
    } else if (st->hits == 2) {
        st->stage2_eax = nc_frame_gpr(f, NC_EAX);
    } else {
        fprintf(stderr, "FAIL: sysop 调用次数超出预期: %u\n", st->hits);
        return false;
    }
    nc_frame_set_eip(f, nc_frame_eip(f) + size);
    return true;
}

static int test_fex_jit(void)
{
    const size_t guest_size = 4u << 20;
    uint8_t *guest_mem = (uint8_t *)mmap(NULL, guest_size, PROT_READ | PROT_WRITE,
                                         MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (guest_mem == MAP_FAILED) {
        perror("mmap guest_mem");
        return 1;
    }

    /*
     * 构造两段 x86 32-bit 测试代码：
     * 主流程位于 guest VA 0x00010000：
     *   xor eax, eax         ; 31 c0
     *   mov ecx, 10          ; b9 0a 00 00 00
     * loop:
     *   add eax, ecx         ; 01 c8
     *   dec ecx              ; 49
     *   jnz loop             ; 75 fb  (-5 字节) -> eax = 55
     *   call helper          ; e8 11 00 00 00 (下一指令在 +16, helper 在 +33, rel32 = +17 = 0x11)
     *   int 0x3f             ; cd 3f  (sysop #1: 记录 eax, 改 eax=0x1337BEEF)
     *   mov ebx, eax         ; 89 c3  (暂存 0x1337BEEF，避开 rdtsc 覆盖 eax/edx)
     *   rdtsc                ; 0f 31
     *   mov eax, ebx         ; 89 d8
     *   add eax, 1           ; 83 c0 01 -> eax = 0x1337BEF0
     *   int 0x3f             ; cd 3f  (sysop #2: 记录最终 eax)
     *   hlt                  ; f4
     *   nop                  ; 90 (占位对齐到 +33)
     *
     * helper (位于 guest VA 0x00010021, 即主码起始 +33 字节):
     *   add eax, eax         ; 01 c0 -> 110
     *   add eax, 13          ; 83 c0 0d -> 123 (偏移 +36 字节为立即数 13，后续改为 20 测失效重编译)
     *   ret                  ; c3
     */
    const uint8_t code_main[] = {
        0x31, 0xc0,                   /* 0..1: xor eax, eax */
        0xb9, 0x0a, 0x00, 0x00, 0x00, /* 2..6: mov ecx, 10 */
        0x01, 0xc8,                   /* 7..8: add eax, ecx */
        0x49,                         /* 9: dec ecx */
        0x75, 0xfb,                   /* 10..11: jnz -5 -> offset 7 */
        0xe8, 0x10, 0x00, 0x00, 0x00, /* 12..16: call +16 -> offset 33 (17+16=33) */
        0xcd, 0x3f,                   /* 17..18: int 0x3f */
        0x89, 0xc3,                   /* 19..20: mov ebx, eax */
        0x0f, 0x31,                   /* 21..22: rdtsc */
        0x89, 0xd8,                   /* 23..24: mov eax, ebx */
        0x83, 0xc0, 0x01,             /* 25..27: add eax, 1 */
        0xcd, 0x3f,                   /* 28..29: int 0x3f */
        0xf4,                         /* 30: hlt */
        0x90, 0x90,                   /* 31..32: padding */
        0x01, 0xc0,                   /* 33..34: add eax, eax */
        0x83, 0xc0, 0x0d,             /* 35..37: add eax, 13 (imm8 在偏移 37) */
        0xc3                          /* 38: ret */
    };
    const uint32_t entry = 0x00010000u;
    const uint32_t esp = 0x00020000u;
    memcpy(guest_mem + entry, code_main, sizeof(code_main));

    JitSmokeState st = {0, 0, 0};
    NcCpuConfig cfg = {
        .membase = guest_mem,
        .sysop = jit_smoke_sysop,
        .opaque = &st,
        .hook_query = NULL,
        .idt_base = 0,
        .idt_limit = 0,
    };

    NcCpu *cpu = nc_cpu_create(&cfg, 0x00030000u);
    if (!cpu) {
        fprintf(stderr, "FAIL: nc_cpu_create 返回 NULL\n");
        munmap(guest_mem, guest_size);
        return 1;
    }

    NcCpuContext ctx;
    nc_context_init(cpu, &ctx, entry, esp);

    /* 校验执行 JIT 前后 Apple Silicon 平台保留寄存器 x18 未被破坏 */
    uint64_t x18_before = 0, x18_after = 0;
    __asm__ volatile("mov %0, x18" : "=r"(x18_before));
    nc_cpu_run(cpu, &ctx);
    __asm__ volatile("mov %0, x18" : "=r"(x18_after));

    if (x18_before != x18_after) {
        fprintf(stderr, "FAIL: JIT 运行破坏了 Darwin 平台寄存器 x18 (0x%llx -> 0x%llx)\n",
                (unsigned long long)x18_before, (unsigned long long)x18_after);
        munmap(guest_mem, guest_size);
        return 1;
    }
    if (st.hits != 2 || st.stage1_eax != 123u || st.stage2_eax != 0x1337BEF0u) {
        fprintf(stderr, "FAIL: FEX JIT 首轮结果异常 hits=%u stage1=0x%x stage2=0x%x\n",
                st.hits, st.stage1_eax, st.stage2_eax);
        munmap(guest_mem, guest_size);
        return 1;
    }
    printf("PASS: FEXCore JIT x86 32-bit 首轮执行 (loop+call/ret+int3f+rdtsc+hlt, eax=%u->0x%08x, x18=0x%llx 不变)\n",
           st.stage1_eax, st.stage2_eax, (unsigned long long)x18_after);

    /* 第二轮：篡改 helper 中的立即数 13 -> 20 并失效翻译缓存，验证 VirtualDontNeed 与重编译 */
    guest_mem[entry + 37] = 20;
    nc_cpu_invalidate(cpu, entry, 0x1000u);

    memset(&st, 0, sizeof(st));
    nc_context_init(cpu, &ctx, entry, esp);
    __asm__ volatile("mov %0, x18" : "=r"(x18_before));
    nc_cpu_run(cpu, &ctx);
    __asm__ volatile("mov %0, x18" : "=r"(x18_after));

    if (x18_before != x18_after || st.hits != 2 || st.stage1_eax != 130u || st.stage2_eax != 0x1337BEF0u) {
        fprintf(stderr, "FAIL: nc_cpu_invalidate 重编译结果异常 hits=%u stage1=%u stage2=0x%x\n",
                st.hits, st.stage1_eax, st.stage2_eax);
        munmap(guest_mem, guest_size);
        return 1;
    }
    printf("PASS: FEXCore 缓存失效重编译验证 (eax=123 -> %u)\n", st.stage1_eax);

    munmap(guest_mem, guest_size);
    return 0;
}

/* ---- M3 阶段专项验证：时钟读取、16 KiB 用户槽 4 KiB 拼装/解映射/块紧缩搬迁、Split 槽与混合权限缺页 ---- */
static NcVm g_m3_vm;
static NcCpu *g_m3_cpu;
static uint64_t g_m3_unaligned_faults;
static uint64_t g_m3_dirty_faults;
static uint64_t g_m3_catchups;

static void m3_on_catch_up(void)
{
    __atomic_fetch_add(&g_m3_catchups, 1, __ATOMIC_RELAXED);
}

static bool m3_sysop(void *opaque, NcFrame *f, enum NcSysOp op, unsigned size)
{
    (void)opaque;
    if (op == NC_SYSOP_INT && size == 2) {
        nc_frame_set_eip(f, nc_frame_eip(f) + size);
        return true;
    }
    return false;
}

static void m3_sig_handler(int sig, siginfo_t *info, void *ucontext)
{
    if (sig == SIGBUS && nc_cpu_unaligned_fault(g_m3_cpu, info->si_code, ucontext)) {
        __atomic_fetch_add(&g_m3_unaligned_faults, 1, __ATOMIC_RELAXED);
        return;
    }
    if (nc_cpu_callret_fault(g_m3_cpu, (uintptr_t)info->si_addr, ucontext)) {
        return;
    }
    if (nc_hle_dirty_fault(info, ucontext)) {
        __atomic_fetch_add(&g_m3_dirty_faults, 1, __ATOMIC_RELAXED);
        return;
    }
    fprintf(stderr, "FAIL: 未处理的异常 sig=%d code=%d addr=%p pc=0x%llx\n", sig, info->si_code, info->si_addr,
            (unsigned long long)nc_sig_pc(ucontext));
    _exit(1);
}

static int test_m3_vm16k_and_faults(void)
{
    /* 1. 验证 nc_cpu_host_cycles() 返回真实 cntvct_el0 增量（排查 AppleClang 分号注释吞指令 bug） */
    const uint64_t c0 = nc_cpu_host_cycles();
    usleep(10000);
    const uint64_t c1 = nc_cpu_host_cycles();
    const uint64_t dc = c1 - c0;
    uint64_t cntfrq = 0;
    __asm__ volatile("mrs %0, cntfrq_el0" : "=r"(cntfrq));
    if (c1 <= c0 || dc < cntfrq / 200u || dc > cntfrq / 2u) {
        fprintf(stderr, "FAIL: nc_cpu_host_cycles 异常 c0=%llu c1=%llu dc=%llu cntfrq=%llu\n",
                (unsigned long long)c0, (unsigned long long)c1, (unsigned long long)dc,
                (unsigned long long)cntfrq);
        return 1;
    }
    printf("PASS: nc_cpu_host_cycles 单调计数正常 (10ms dc=%llu, cntfrq=%llu)\n",
           (unsigned long long)dc, (unsigned long long)cntfrq);

    /* 2. 初始化 64 MiB NcVm 与 HLE 脏页追踪基础设施 */
    if (!nc_vm_init(&g_m3_vm, NC_RAM_RETAIL)) {
        fprintf(stderr, "FAIL: nc_vm_init(64 MiB) 失败\n");
        return 1;
    }
    if (g_m3_vm.host_page != 16384u) {
        fprintf(stderr, "FAIL: 非预期宿主页大小 %u\n", g_m3_vm.host_page);
        return 1;
    }
    const uint32_t free_init = nc_vm_free_bytes(&g_m3_vm);

    /* 3. 同 16 KiB 槽位内 4 KiB 非对齐拼装、槽复用与部分解映射验证 */
    const uint32_t va0 = 0x00100000u, va1 = 0x00101000u, va3 = 0x00103000u;
    if (!nc_vm_alloc_at(&g_m3_vm, va0, NC_PAGE, NULL) ||
        !nc_vm_alloc_at(&g_m3_vm, va1, NC_PAGE, NULL) ||
        !nc_vm_alloc_at(&g_m3_vm, va3, NC_PAGE, NULL)) {
        fprintf(stderr, "FAIL: 同 16 KiB 槽位拼装 nc_vm_alloc_at 失败\n");
        return 1;
    }
    const uint32_t pa0 = nc_vm_phys(&g_m3_vm, va0);
    const uint32_t pa1 = nc_vm_phys(&g_m3_vm, va1);
    const uint32_t pa3 = nc_vm_phys(&g_m3_vm, va3);
    if (pa0 == UINT32_MAX || pa1 != pa0 + NC_PAGE || pa3 != pa0 + 3 * NC_PAGE || (pa0 & 0x3FFFu) != 0) {
        fprintf(stderr, "FAIL: 槽复用未命中同一 16 KiB 物理块 pa0=%08x pa1=%08x pa3=%08x\n", pa0, pa1, pa3);
        return 1;
    }
    nc_vm_wr32(&g_m3_vm, va0, 0xAAAA0000u);
    nc_vm_wr32(&g_m3_vm, va1, 0xBBBB1111u);
    nc_vm_wr32(&g_m3_vm, va3, 0xDDDD3333u);
    if (nc_rd32(g_m3_vm.phys + pa0) != 0xAAAA0000u ||
        nc_rd32(g_m3_vm.phys + pa1) != 0xBBBB1111u ||
        nc_rd32(g_m3_vm.phys + pa3) != 0xDDDD3333u) {
        fprintf(stderr, "FAIL: 16 KiB 用户槽与 vm->phys 别名一致性校验失败\n");
        return 1;
    }

    /* 部分解映射 va1：va0 和 va3 必须安然无恙，且 pa1 进入 HOLD 不被外借 */
    if (!nc_vm_unmap(&g_m3_vm, va1, NC_PAGE)) {
        fprintf(stderr, "FAIL: 部分 nc_vm_unmap(va1) 失败\n");
        return 1;
    }
    nc_vm_free_phys(&g_m3_vm, pa1, NC_PAGE);
    if (g_m3_vm.page_used[pa1 / NC_PAGE] != NC_PAGE_SLOT_HOLD ||
        nc_vm_rd32(&g_m3_vm, va0) != 0xAAAA0000u ||
        nc_vm_rd32(&g_m3_vm, va3) != 0xDDDD3333u) {
        fprintf(stderr, "FAIL: 部分 unmap 破坏相邻 4 KiB 页或 HOLD 状态错误\n");
        return 1;
    }
    /* 再次提交 va1 时应直接复用同一个物理页 pa1 */
    if (!nc_vm_alloc_at(&g_m3_vm, va1, NC_PAGE, NULL) || nc_vm_phys(&g_m3_vm, va1) != pa1) {
        fprintf(stderr, "FAIL: 解映射子页重新提交未能复用原 HOLD 页\n");
        return 1;
    }

    /* 4. 16 KiB 块级物理紧缩 relocate 验证：精确覆盖 pa0 所在 64 KiB 窗口，强迫将其搬离 */
    uint32_t moved = 0;
    const uint32_t lo_bound = (pa0 & ~0xFFFFu);
    const uint32_t hi_bound = lo_bound + 0x10000u;
    const uint32_t blk = nc_vm_alloc_phys_top(&g_m3_vm, 0x10000u, lo_bound, hi_bound, 0x10000u, &moved);
    if (blk == UINT32_MAX || moved == 0) {
        fprintf(stderr, "FAIL: nc_vm_alloc_phys_top 触发 16 KiB 块紧缩搬迁失败 blk=%08x moved=%u\n", blk, moved);
        return 1;
    }
    const uint32_t pa0_after = nc_vm_phys(&g_m3_vm, va0);
    if (pa0_after == UINT32_MAX || pa0_after == pa0 || (pa0_after & 0x3FFFu) != 0 ||
        nc_vm_rd32(&g_m3_vm, va0) != 0xAAAA0000u || nc_vm_rd32(&g_m3_vm, va3) != 0xDDDD3333u) {
        fprintf(stderr, "FAIL: 16 KiB 紧缩搬迁后数据或 VA->PA 映射损坏 pa0_after=%08x\n", pa0_after);
        return 1;
    }
    nc_vm_free_phys(&g_m3_vm, blk, 0x10000u);

    /* 全清空后检验零物理页泄漏 */
    if (!nc_vm_unmap(&g_m3_vm, va0, 0x4000u)) {
        fprintf(stderr, "FAIL: 整槽 unmap 失败\n");
        return 1;
    }
    nc_vm_free_phys(&g_m3_vm, pa0_after, NC_PAGE);
    nc_vm_free_phys(&g_m3_vm, pa0_after + NC_PAGE, NC_PAGE);
    nc_vm_free_phys(&g_m3_vm, pa0_after + 3 * NC_PAGE, NC_PAGE);
    if (nc_vm_free_bytes(&g_m3_vm) != free_init) {
        fprintf(stderr, "FAIL: 全解映射后物理页未完整回收 free=%u init=%u\n",
                nc_vm_free_bytes(&g_m3_vm), free_init);
        return 1;
    }
    printf("PASS: 16 KiB 槽位拼装/部分unmap复用/块级物理紧缩迁移/零泄漏验证\n");

    /* 5. 安装信号处理器，用真实 FEX JIT 验证 Split Slot + noaccess 邻居 + W2 写保护 + 真对齐故障 */
    hle_guestmem_init(g_m3_vm.phys, g_m3_vm.ram_size, 0);
    hle_barrier_init(g_m3_vm.ram_size);
    nc_hle_dirty_init(&g_m3_vm);

    struct sigaction sa, old_segv, old_bus;
    memset(&sa, 0, sizeof(sa));
    sa.sa_sigaction = m3_sig_handler;
    sa.sa_flags = SA_SIGINFO;
    sigemptyset(&sa.sa_mask);
    sigaction(SIGSEGV, &sa, &old_segv);
    sigaction(SIGBUS, &sa, &old_bus);

    /* 5A. Split Slot 准备：将两个不连续 4 KiB 物理页映射到同一个 16 KiB 槽 (0x00200000, 0x00201000) */
    const uint32_t split_va0 = 0x00200000u, split_va1 = 0x00201000u;
    const uint32_t spa_a = nc_vm_alloc_phys_ex(&g_m3_vm, 0x8000u, 0, g_m3_vm.ram_size, 0x4000u, false);
    if (spa_a == UINT32_MAX ||
        !nc_vm_map(&g_m3_vm, split_va0, spa_a + NC_PAGE, NC_PAGE) ||
        !nc_vm_map(&g_m3_vm, split_va1, spa_a + 4 * NC_PAGE + 2 * NC_PAGE, NC_PAGE)) {
        fprintf(stderr, "FAIL: Split Slot 映射准备失败\n");
        return 1;
    }
    if (!nc_vm_is_split_va(&g_m3_vm, split_va0)) {
        fprintf(stderr, "FAIL: 非同余 4 KiB 映射未正确降级为 NC_SLOT_SPLIT\n");
        return 1;
    }
    nc_wr32(g_m3_vm.phys + spa_a + NC_PAGE, 0x11223344u);

    /* 5B. noaccess 伪共享邻居准备：在同一 16 KiB 连续物理块中，子页 0 设 noaccess，子页 1 普通可读写 */
    const uint32_t mix_spa = nc_vm_alloc_phys_ex(&g_m3_vm, 0x4000u, 0, g_m3_vm.ram_size, 0x4000u, false);
    const uint32_t wp_spa = nc_vm_alloc_phys_ex(&g_m3_vm, 0x4000u, 0, g_m3_vm.ram_size, 0x4000u, false);
    if (mix_spa == UINT32_MAX || wp_spa == UINT32_MAX) {
        fprintf(stderr, "FAIL: 分配混合权限测试块失败\n");
        return 1;
    }
    nc_wr32(g_m3_vm.phys + mix_spa + NC_PAGE, 0x55667788u);
    nc_vm_noaccess(&g_m3_vm, mix_spa, 1, true);
    /* 测试 W2 写保护伪共享：子页 0 和子页 1 都处于 NC_WP_CLEAN */
    nc_vm_protect_pages(&g_m3_vm, wp_spa, 2, true);
    /* 测试真非对齐原子访问：跨越 16 字节边界的 dword */
    const uint32_t aln_spa = nc_vm_alloc_phys_ex(&g_m3_vm, 0x4000u, 0, g_m3_vm.ram_size, 0x4000u, false);
    const uint32_t aln_va = NC_CONTIG_WINDOW | (aln_spa + 14u);
    nc_wr32(g_m3_vm.phys + aln_spa + 14u, 0x12340009u);

    /* 5C. 16 KiB 边缘块隔离与 g_cspan 偏移区间精确命中准备 */
    const uint32_t edge_spa = nc_vm_alloc_phys_ex(&g_m3_vm, 0xC000u, 0, g_m3_vm.ram_size, 0x4000u, false);
    const uint32_t cspan_spa = nc_vm_alloc_phys_ex(&g_m3_vm, 0x4000u, 0, g_m3_vm.ram_size, 0x4000u, false);
    if (edge_spa == UINT32_MAX || cspan_spa == UINT32_MAX) {
        fprintf(stderr, "FAIL: 分配 16 KiB 边缘块与 cspan 测试物理页失败\n");
        return 1;
    }
    const uint32_t target_pa = edge_spa + 0x1000u;
    const uint32_t target_len = 0x8000u; /* 跨越 3 个 16 KiB 块：首块含邻居 0..0x1000，中块纯内部，尾块含邻居 */
    uint32_t w0_before = 0, wl_before = 0;
    const uint64_t sum_before = hle_mem_wseq_sum(target_pa, target_len, &w0_before, &wl_before);
    const uint64_t in_before = sum_before - w0_before - wl_before;
    nc_vm_protect_pages(&g_m3_vm, edge_spa, 4, true);

    g_m3_catchups = 0;
    hle_barrier_set_catch_up(m3_on_catch_up);
    hle_barrier_arm_copied(cspan_spa + 0x200u, 0x400u);
    const uint32_t edge_nbr_va = NC_CONTIG_WINDOW | (edge_spa + 0x10u);
    const uint32_t cspan_hit_va = NC_CONTIG_WINDOW | (cspan_spa + 0x240u);

    /* 代码与栈：按 16 KiB 对齐映射 */
    const uint32_t code_va = 0x00300000u, stack_va = 0x00310000u;
    if (!nc_vm_alloc_at(&g_m3_vm, code_va, 0x4000u, NULL) ||
        !nc_vm_alloc_at(&g_m3_vm, stack_va, 0x4000u, NULL)) {
        fprintf(stderr, "FAIL: M3 JIT 代码/栈页分配失败\n");
        return 1;
    }
    /*
     * 构造测试 x86 机器码：
     * 1) Split Slot:
     *    mov eax, [0x00200000]        ; a1 00 00 20 00
     *    add eax, 0x11111111          ; 05 11 11 11 11 -> 0x22334455
     *    mov [0x00201000], eax        ; a3 00 10 20 00
     * 2) noaccess 伪共享邻居 (NC_CONTIG_WINDOW + mix_spa + 0x1000):
     *    mov eax, [nbr_va]            ; a1 <nbr_va>
     *    xor eax, 0x0f0f0f0f          ; 35 0f 0f 0f 0f
     *    mov [nbr_va], eax            ; a3 <nbr_va>
     * 3) W2 写保护 (写 wp_va 一次，再写 wp_va+4 一次；应只触发 1 次缺页且同 16K 邻居一并标脏开放):
     *    mov dword [wp_va], 0xdeadbeef     ; c7 05 <wp_va> ef be ad de
     *    mov dword [wp_va+4], 0xcafebabe   ; c7 05 <wp_va+4> be ba fe ca
     * 4) 真跨 16B 边界锁定原子自增:
     *    mov ecx, aln_va              ; b9 <aln_va>
     *    lock inc dword [ecx]         ; f0 ff 01
     * 5) hlt                        ; f4
     */
    const uint32_t nbr_va = NC_CONTIG_WINDOW | (mix_spa + NC_PAGE);
    const uint32_t wp_va = NC_CONTIG_WINDOW | wp_spa;
    uint8_t *cp = (uint8_t *)nc_vm_host(&g_m3_vm, code_va);
    size_t pos = 0;
#define EMIT_U8(v) do { cp[pos++] = (uint8_t)(v); } while (0)
#define EMIT_U32(v) do { uint32_t _x = (v); memcpy(cp + pos, &_x, 4); pos += 4; } while (0)
    EMIT_U8(0xA1); EMIT_U32(split_va0);
    EMIT_U8(0x05); EMIT_U32(0x11111111u);
    EMIT_U8(0xA3); EMIT_U32(split_va1);
    EMIT_U8(0xA1); EMIT_U32(nbr_va);
    EMIT_U8(0x35); EMIT_U32(0x0F0F0F0Fu);
    EMIT_U8(0xA3); EMIT_U32(nbr_va);
    EMIT_U8(0xC7); EMIT_U8(0x05); EMIT_U32(wp_va); EMIT_U32(0xDEADBEEFu);
    EMIT_U8(0xC7); EMIT_U8(0x05); EMIT_U32(wp_va + 4u); EMIT_U32(0xCAFEBABEu);
    EMIT_U8(0xB9); EMIT_U32(aln_va);
    EMIT_U8(0xF0); EMIT_U8(0xFF); EMIT_U8(0x01);
    /* 5) 写入未对齐目标首 16 KiB 块内邻居子页，及非 0 页内偏移的 g_cspan 区间 */
    EMIT_U8(0xC7); EMIT_U8(0x05); EMIT_U32(edge_nbr_va); EMIT_U32(0x13572468u);
    EMIT_U8(0xC7); EMIT_U8(0x05); EMIT_U32(cspan_hit_va); EMIT_U32(0x24681357u);
    EMIT_U8(0xF4);
#undef EMIT_U8
#undef EMIT_U32

    NcCpuConfig cfg = {
        .membase = g_m3_vm.base,
        .sysop = m3_sysop,
        .opaque = NULL,
        .hook_query = NULL,
        .idt_base = 0,
        .idt_limit = 0,
    };
    g_m3_cpu = nc_cpu_create(&cfg, 0);
    if (!g_m3_cpu) {
        fprintf(stderr, "FAIL: M3 nc_cpu_create 失败\n");
        return 1;
    }
    NcCpuContext ctx;
    nc_context_init(g_m3_cpu, &ctx, code_va, stack_va + 0x3000u);

    g_m3_unaligned_faults = 0;
    g_m3_dirty_faults = 0;
    nc_cpu_run(g_m3_cpu, &ctx);

    sigaction(SIGSEGV, &old_segv, NULL);
    sigaction(SIGBUS, &old_bus, NULL);
    hle_barrier_set_catch_up(NULL);

    /* 校验 16 KiB 首块邻居写入不影响内部块 wseq 且精准触发非 0 偏移 g_cspan catch_up */
    uint32_t w0_after = 0, wl_after = 0;
    const uint64_t sum_after = hle_mem_wseq_sum(target_pa, target_len, &w0_after, &wl_after);
    const uint64_t in_after = sum_after - w0_after - wl_after;
    if (w0_after <= w0_before || in_after != in_before || wl_after != wl_before) {
        fprintf(stderr, "FAIL: 16 KiB 边缘块 wseq 统计隔离异常 w0=(%u->%u) in=(%llu->%llu) wl=(%u->%u)\n",
                w0_before, w0_after, (unsigned long long)in_before, (unsigned long long)in_after,
                wl_before, wl_after);
        return 1;
    }
    if (g_m3_catchups != 1u) {
        fprintf(stderr, "FAIL: 非 0 偏移 g_cspan catch_up 回调次数异常 got=%llu expect=1\n",
                (unsigned long long)g_m3_catchups);
        return 1;
    }
    /* 校验同一 16 KiB 宿主页脏位被他处清除后，写序计数依然严格保持增长 */
    (void)hle_mem_written(edge_spa, NC_PAGE);
    uint32_t w0_cleared = 0, wl_cleared = 0;
    (void)hle_mem_wseq_sum(target_pa, target_len, &w0_cleared, &wl_cleared);
    if (w0_cleared <= w0_before) {
        fprintf(stderr, "FAIL: 清除脏位后 16 KiB 首块写序未保持增长 w0=(%u->%u)\n",
                w0_before, w0_cleared);
        return 1;
    }
    nc_vm_free_phys(&g_m3_vm, edge_spa, 0xC000u);
    nc_vm_free_phys(&g_m3_vm, cspan_spa, 0x4000u);

    /* 校验 Split Slot、noaccess 伪共享邻居、W2 写保护、真非对齐原子自增全量通过 */
    const uint32_t split_res = nc_rd32(g_m3_vm.phys + spa_a + 6 * NC_PAGE);
    const uint32_t nbr_res = nc_rd32(g_m3_vm.phys + mix_spa + NC_PAGE);
    const uint32_t wp_res0 = nc_rd32(g_m3_vm.phys + wp_spa);
    const uint32_t wp_res1 = nc_rd32(g_m3_vm.phys + wp_spa + 4u);
    const uint32_t aln_res = nc_rd32(g_m3_vm.phys + aln_spa + 14u);
    if (split_res != 0x22334455u) {
        fprintf(stderr, "FAIL: Split Slot JIT 读写失败 split_res=%08x\n", split_res);
        return 1;
    }
    if (nbr_res != (0x55667788u ^ 0x0F0F0F0Fu) || !nc_vm_noaccess_has(&g_m3_vm, mix_spa)) {
        fprintf(stderr, "FAIL: noaccess 伪共享邻居仿真或护卫保持失败 nbr_res=%08x na=%d\n",
                nbr_res, nc_vm_noaccess_has(&g_m3_vm, mix_spa));
        return 1;
    }
    if (wp_res0 != 0xDEADBEEFu || wp_res1 != 0xCAFEBABEu ||
        g_m3_vm.wp[wp_spa / NC_PAGE] != NC_WP_WRITTEN ||
        g_m3_vm.wp[(wp_spa + NC_PAGE) / NC_PAGE] != NC_WP_WRITTEN) {
        fprintf(stderr, "FAIL: W2 16 KiB 组合并标脏失败 wp0=%08x wp1=%08x status=(%u,%u)\n",
                wp_res0, wp_res1, g_m3_vm.wp[wp_spa / NC_PAGE], g_m3_vm.wp[(wp_spa + NC_PAGE) / NC_PAGE]);
        return 1;
    }
    if (aln_res != 0x1234000Au || g_m3_unaligned_faults == 0 || g_m3_dirty_faults == 0) {
        fprintf(stderr, "FAIL: 对齐故障与保护缺页信号协同异常 aln_res=%08x unaligned=%llu dirty=%llu\n",
                aln_res, (unsigned long long)g_m3_unaligned_faults, (unsigned long long)g_m3_dirty_faults);
        return 1;
    }
    printf("PASS: Split槽仿真 + noaccess邻居隔离 + W2写保护合并 + ESR精准对齐故障 + 16K边缘块与cspan回归 (dirty=%llu unaligned=%llu)\n",
           (unsigned long long)g_m3_dirty_faults, (unsigned long long)g_m3_unaligned_faults);
    return 0;
}
#endif

static void *sem_waker(void *arg)
{
    HleSem *sem = (HleSem *)arg;
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    ts.tv_nsec += 10000000L;
    if (ts.tv_nsec >= 1000000000L) {
        ts.tv_sec++;
        ts.tv_nsec -= 1000000000L;
    }
    nc_sleep_until_mono(&ts);
    hle_sem_post(sem);
    return NULL;
}

static int test_sync_and_sleep(void)
{
    nc_set_current_thread_name("haku-based-smk");
    if (nc_tid() == 0) {
        fprintf(stderr, "FAIL: nc_tid() 返回 0\n");
        return 1;
    }

    HleSem sem;
    hle_sem_init(&sem, 0);
    if (hle_sem_trywait(&sem)) {
        fprintf(stderr, "FAIL: 初始为 0 的 HleSem 不应 trywait 成功\n");
        return 1;
    }
    if (hle_sem_timedwait(&sem, 15)) {
        fprintf(stderr, "FAIL: 无信号时 HleSem timedwait 应当超时\n");
        return 1;
    }
    HleThread th;
    hle_thread_create(&th, "sem-waker", sem_waker, &sem, HLE_THREAD_JOINABLE);
    const bool woken = hle_sem_timedwait(&sem, 500);
    hle_thread_join(&th);
    hle_sem_destroy(&sem);
    if (!woken) {
        fprintf(stderr, "FAIL: HleSem timedwait 未能被唤醒\n");
        return 1;
    }

    HleMutex mu;
    HleCond cv;
    hle_mutex_init(&mu);
    hle_cond_init(&cv);
    hle_mutex_lock(&mu);
    const bool cond_ok = hle_cond_timedwait(&cv, &mu, 15);
    hle_mutex_unlock(&mu);
    hle_cond_destroy(&cv);
    hle_mutex_destroy(&mu);
    if (cond_ok) {
        fprintf(stderr, "FAIL: 无通知时 HleCond timedwait 应当超时\n");
        return 1;
    }

    const int64_t t0 = hle_now_ns();
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    ts.tv_nsec += 10000000L;
    if (ts.tv_nsec >= 1000000000L) {
        ts.tv_sec++;
        ts.tv_nsec -= 1000000000L;
    }
    nc_sleep_until_mono(&ts);
    const double ms = (double)(hle_now_ns() - t0) / 1e6;
    if (ms < 8.0 || ms > 100.0) {
        fprintf(stderr, "FAIL: nc_sleep_until_mono(10ms) 实际耗时 %.2f ms\n", ms);
        return 1;
    }
    printf("PASS: 线程同步与高精度定时睡眠 (10ms 实测 %.2f ms)\n", ms);
    return 0;
}

static int test_shm_alias(void)
{
    const size_t size = 64u << 20;
    const int fd = nc_create_anon_shm("haku-based-mac-smoke", size);
    if (fd < 0) {
        perror("nc_create_anon_shm");
        return 1;
    }
    volatile uint32_t *a = (volatile uint32_t *)mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    volatile uint32_t *b = (volatile uint32_t *)mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (a == MAP_FAILED || b == MAP_FAILED) {
        perror("mmap");
        close(fd);
        return 1;
    }
    const size_t tail_idx = (size / sizeof(uint32_t)) - 1;
    a[0] = 0x12345678u;
    a[tail_idx] = 0xCAFEBABEu;
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    const bool ok = (b[0] == 0x12345678u) && (b[tail_idx] == 0xCAFEBABEu);
    munmap((void *)a, size);
    munmap((void *)b, size);
    close(fd);
    if (!ok) {
        fprintf(stderr, "FAIL: 64 MiB 共享内存双映射别名读写不一致\n");
        return 1;
    }
    printf("PASS: 64 MiB 匿名共享内存双视图别名映射\n");
    return 0;
}

static int test_moltenvk(void)
{
    const char *base = hle_host_base_path();
    printf("INFO: hle_host_base_path = %s\n", base);
    const int rc = hle_vk_init();
    if (rc != 0 || !g_hvk.caps.floor_ok) {
        fprintf(stderr, "FAIL: hle_vk_init rc=%d floor_ok=%d missing=%s\n",
                rc, g_hvk.caps.floor_ok, g_hvk.caps.missing);
        return 1;
    }
    printf("PASS: MoltenVK 初始化成功\n");
    printf("INFO: device=\"%s\" api=%u.%u.%u driver=0x%x floor=ok\n",
           g_hvk.props.deviceName,
           VK_API_VERSION_MAJOR(g_hvk.props.apiVersion),
           VK_API_VERSION_MINOR(g_hvk.props.apiVersion),
           VK_API_VERSION_PATCH(g_hvk.props.apiVersion),
           g_hvk.props.driverVersion);
    printf("INFO: vk13=%d dyn_render=%d sync2=%d bindless=%d bc=%d d24s8=%d x4444=%d "
           "vids=%d eds1=%d eds2=%d eds3=%d push=%d push_desc=%d swapchain=%d "
           "wide_lines=%d depth_clamp=%d local_read=%d\n",
           g_hvk.caps.vk13, g_hvk.caps.dyn_render, g_hvk.caps.sync2, g_hvk.caps.bindless,
           g_hvk.caps.bc, g_hvk.caps.d24s8, g_hvk.caps.x4444, g_hvk.caps.vids,
           g_hvk.caps.eds1, g_hvk.caps.eds2, g_hvk.caps.eds3, g_hvk.caps.push,
           g_hvk.caps.push_desc, g_hvk.caps.swapchain, g_hvk.caps.wide_lines,
           g_hvk.caps.depth_clamp, g_hvk.caps.local_read);
    return 0;
}

/* ---- M4 阶段前端原语回归测试：呈现释放、USB 手柄状态、音频暂停、CVDisplayLink VSync ---- */
static int test_m4_frontend_primitives(void)
{
    if (!nc_present_init()) {
        fprintf(stderr, "FAIL: nc_present_init 返回 false\n");
        return 1;
    }
    /* 无窗口条件下重复释放需保持安全幂等 */
    nc_present_drop();
    nc_present_drop();

    /* 校验手柄玩家掩码与 Xbox Duke 状态写入 */
    nc_dev_ohci_set_pads(0x3);
    NcPadState pad = {0};
    pad.buttons = NC_PAD_START | NC_PAD_DPAD_UP;
    pad.analog[0] = 0xFF;
    pad.lx = 16384;
    pad.ly = -16384;
    nc_pad_set(0, &pad);
    uint16_t rl = 0xFFFFu, rr = 0xFFFFu;
    nc_pad_rumble(0, &rl, &rr);

    /* 校验 AudioQueue 暂停控制接口在未打开设备时的安全性 */
    nc_audio_set_paused(true);
    nc_audio_set_paused(false);

    /* 校验 CVDisplayLink VSync 启动、节拍估算与停止隔离 */
    nc_vsync_start();
    usleep(120 * 1000);
    const uint64_t ticks = nc_vsync_count();
    struct timespec now_ts;
    clock_gettime(CLOCK_MONOTONIC, &now_ts);
    const uint64_t now_mono = (uint64_t)now_ts.tv_sec * 1000000000ull + (uint64_t)now_ts.tv_nsec;
    const uint64_t next_vs = nc_dev_nv2a_next_vsync(now_mono);
    nc_vsync_stop();
    const uint64_t stopped_ticks = nc_vsync_count();
    usleep(60 * 1000);
    const uint64_t after_stop_ticks = nc_vsync_count();

    if (ticks > 0) {
        if (next_vs <= now_mono) {
            fprintf(stderr, "FAIL: CVDisplayLink 已触发 %llu 次但 next_vsync (%llu) <= now (%llu)\n",
                    (unsigned long long)ticks, (unsigned long long)next_vs, (unsigned long long)now_mono);
            return 1;
        }
        if (after_stop_ticks > stopped_ticks + 1) {
            fprintf(stderr, "FAIL: nc_vsync_stop 后计数器仍增长 (%llu -> %llu)\n",
                    (unsigned long long)stopped_ticks, (unsigned long long)after_stop_ticks);
            return 1;
        }
        printf("PASS: M4 前端原语通过 (vsync=%llu, dt=%.2f ms, stop_frozen=%llu)\n",
               (unsigned long long)ticks, (double)(next_vs - now_mono) / 1e6,
               (unsigned long long)after_stop_ticks);
    } else {
        printf("PASS: M4 前端原语通过 (无活动显示器，CVDisplayLink 允许降级运行)\n");
    }
    return 0;
}

int main(void)
{
    if (test_sync_and_sleep() != 0) {
        return 1;
    }
    if (test_shm_alias() != 0) {
        return 1;
    }
    if (test_moltenvk() != 0) {
        return 1;
    }
#ifdef HAKU_BASED_MAC_WITH_FEX
    if (test_fex_jit() != 0) {
        return 1;
    }
    if (test_m3_vm16k_and_faults() != 0) {
        return 1;
    }
    if (test_m4_frontend_primitives() != 0) {
        return 1;
    }
    printf("M1_SMOKE_PASS\n");
    printf("M2_JIT_SMOKE_PASS\n");
    printf("M3_VM16K_SMOKE_PASS\n");
    printf("M4_FRONTEND_SMOKE_PASS\n");
#else
    if (test_m4_frontend_primitives() != 0) {
        return 1;
    }
    printf("M1_SMOKE_PASS\n");
    printf("M4_FRONTEND_SMOKE_PASS\n");
#endif
    return 0;
}
