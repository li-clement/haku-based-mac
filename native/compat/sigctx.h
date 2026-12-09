/*
 * haku-based-mac ARM64 信号上下文兼容层：统一封装 Linux 与 macOS (Darwin) 在
 * SIGSEGV / SIGBUS / SIGPROF 处理器中对寄存器、PC、SP、PSTATE、
 * SIMD (v0-v31) 及数据异常 ESR 的读写操作。
 */
#ifndef NATIVE_COMPAT_SIGCTX_H
#define NATIVE_COMPAT_SIGCTX_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __APPLE__
#include <signal.h>
#include <sys/ucontext.h>
#else
#include <asm/sigcontext.h>
#include <ucontext.h>
#endif

#ifdef __cplusplus
extern "C" {
#endif

#ifdef __APPLE__

/* 读取指令指针 PC */
static inline uintptr_t nc_sig_pc(const void *ucontext)
{
    const ucontext_t *uc = (const ucontext_t *)ucontext;
    return (uintptr_t)uc->uc_mcontext->__ss.__pc;
}

/* 修改指令指针 PC */
static inline void nc_sig_set_pc(void *ucontext, uintptr_t pc)
{
    ucontext_t *uc = (ucontext_t *)ucontext;
    uc->uc_mcontext->__ss.__pc = (uint64_t)pc;
}

/* 读取栈指针 SP */
static inline uintptr_t nc_sig_sp(const void *ucontext)
{
    const ucontext_t *uc = (const ucontext_t *)ucontext;
    return (uintptr_t)uc->uc_mcontext->__ss.__sp;
}

/* 修改栈指针 SP */
static inline void nc_sig_set_sp(void *ucontext, uintptr_t sp)
{
    ucontext_t *uc = (ucontext_t *)ucontext;
    uc->uc_mcontext->__ss.__sp = (uint64_t)sp;
}

/* 读取通用寄存器 x0-x30（不含 SP/XZR） */
static inline uint64_t nc_sig_reg(const void *ucontext, unsigned reg)
{
    const ucontext_t *uc = (const ucontext_t *)ucontext;
    if (reg <= 28) {
        return uc->uc_mcontext->__ss.__x[reg];
    }
    if (reg == 29) {
        return uc->uc_mcontext->__ss.__fp;
    }
    if (reg == 30) {
        return uc->uc_mcontext->__ss.__lr;
    }
    return 0;
}

/* 写入通用寄存器 x0-x30 */
static inline void nc_sig_set_reg(void *ucontext, unsigned reg, uint64_t val)
{
    ucontext_t *uc = (ucontext_t *)ucontext;
    if (reg <= 28) {
        uc->uc_mcontext->__ss.__x[reg] = val;
    } else if (reg == 29) {
        uc->uc_mcontext->__ss.__fp = val;
    } else if (reg == 30) {
        uc->uc_mcontext->__ss.__lr = val;
    }
}

/* 获取通用寄存器或 SP（reg == 31）的指针，用于基址回写 */
static inline uint64_t *nc_sig_base_ptr(void *ucontext, unsigned reg)
{
    ucontext_t *uc = (ucontext_t *)ucontext;
    if (reg <= 28) {
        return (uint64_t *)&uc->uc_mcontext->__ss.__x[reg];
    }
    if (reg == 29) {
        return (uint64_t *)&uc->uc_mcontext->__ss.__fp;
    }
    if (reg == 30) {
        return (uint64_t *)&uc->uc_mcontext->__ss.__lr;
    }
    if (reg == 31) {
        return (uint64_t *)&uc->uc_mcontext->__ss.__sp;
    }
    return NULL;
}

/* 获取通用寄存器数组起始指针（仅 x0-x28 可连续索引，外部调用应优先使用 nc_sig_reg） */
static inline const uint64_t *nc_sig_gprs(const void *ucontext)
{
    const ucontext_t *uc = (const ucontext_t *)ucontext;
    return (const uint64_t *)uc->uc_mcontext->__ss.__x;
}

static inline uint64_t *nc_sig_gprs_mut(void *ucontext)
{
    ucontext_t *uc = (ucontext_t *)ucontext;
    return (uint64_t *)uc->uc_mcontext->__ss.__x;
}

/* 读取处理器状态寄存器 CPSR/PSTATE */
static inline uint64_t nc_sig_pstate(const void *ucontext)
{
    const ucontext_t *uc = (const ucontext_t *)ucontext;
    return (uint64_t)uc->uc_mcontext->__ss.__cpsr;
}

/* 获取 128 位 SIMD/FP 寄存器指针（v0-v31） */
static inline __uint128_t *nc_sig_vreg_ptr(void *ucontext, unsigned reg)
{
    ucontext_t *uc = (ucontext_t *)ucontext;
    return reg < 32 ? (__uint128_t *)&uc->uc_mcontext->__ns.__v[reg] : NULL;
}

static inline const __uint128_t *nc_sig_cvreg_ptr(const void *ucontext, unsigned reg)
{
    const ucontext_t *uc = (const ucontext_t *)ucontext;
    return reg < 32 ? (const __uint128_t *)&uc->uc_mcontext->__ns.__v[reg] : NULL;
}

/* 通过 ESR.ISS.WnR（第 6 位）判断当前数据访问异常是否为写操作 */
static inline bool nc_sig_is_write(const void *ucontext)
{
    const ucontext_t *uc = (const ucontext_t *)ucontext;
    return ((uc->uc_mcontext->__es.__esr >> 6) & 1u) != 0;
}

/* 通过 ESR_ELx 的 EC (0x24: 下级异常级 Data Abort) 与 DFSC (0x21: Alignment fault)
 * 精准判断是否为真正的非对齐访存故障；macOS 上内存保护缺页也会投递 SIGBUS 且 si_code==1 (BUS_ADRALN) */
static inline bool nc_sig_is_alignment_fault(const void *ucontext)
{
    const ucontext_t *uc = (const ucontext_t *)ucontext;
    const uint32_t esr = (uint32_t)uc->uc_mcontext->__es.__esr;
    return ((esr >> 26) == 0x24u) && ((esr & 0x3Fu) == 0x21u);
}

#else /* Linux / Android ARM64 */

static inline const struct _aarch64_ctx *nc_sig_record(const ucontext_t *uc, uint32_t magic)
{
    const uint8_t *area = (const uint8_t *)uc->uc_mcontext.__reserved;
    for (size_t off = 0; off + sizeof(struct _aarch64_ctx) <= sizeof(uc->uc_mcontext.__reserved);) {
        const struct _aarch64_ctx *head = (const struct _aarch64_ctx *)(area + off);
        if (head->magic == magic) {
            return head;
        }
        if (!head->magic || !head->size) {
            break;
        }
        off += head->size;
    }
    return NULL;
}

static inline uintptr_t nc_sig_pc(const void *ucontext)
{
    const ucontext_t *uc = (const ucontext_t *)ucontext;
    return (uintptr_t)uc->uc_mcontext.pc;
}

static inline void nc_sig_set_pc(void *ucontext, uintptr_t pc)
{
    ucontext_t *uc = (ucontext_t *)ucontext;
    uc->uc_mcontext.pc = (uint64_t)pc;
}

static inline uintptr_t nc_sig_sp(const void *ucontext)
{
    const ucontext_t *uc = (const ucontext_t *)ucontext;
    return (uintptr_t)uc->uc_mcontext.sp;
}

static inline void nc_sig_set_sp(void *ucontext, uintptr_t sp)
{
    ucontext_t *uc = (ucontext_t *)ucontext;
    uc->uc_mcontext.sp = (uint64_t)sp;
}

static inline uint64_t nc_sig_reg(const void *ucontext, unsigned reg)
{
    const ucontext_t *uc = (const ucontext_t *)ucontext;
    return reg < 31 ? (uint64_t)uc->uc_mcontext.regs[reg] : 0;
}

static inline void nc_sig_set_reg(void *ucontext, unsigned reg, uint64_t val)
{
    ucontext_t *uc = (ucontext_t *)ucontext;
    if (reg < 31) {
        uc->uc_mcontext.regs[reg] = val;
    }
}

static inline uint64_t *nc_sig_base_ptr(void *ucontext, unsigned reg)
{
    ucontext_t *uc = (ucontext_t *)ucontext;
    if (reg < 31) {
        return (uint64_t *)&uc->uc_mcontext.regs[reg];
    }
    if (reg == 31) {
        return (uint64_t *)&uc->uc_mcontext.sp;
    }
    return NULL;
}

static inline const uint64_t *nc_sig_gprs(const void *ucontext)
{
    const ucontext_t *uc = (const ucontext_t *)ucontext;
    return (const uint64_t *)uc->uc_mcontext.regs;
}

static inline uint64_t *nc_sig_gprs_mut(void *ucontext)
{
    ucontext_t *uc = (ucontext_t *)ucontext;
    return (uint64_t *)uc->uc_mcontext.regs;
}

static inline uint64_t nc_sig_pstate(const void *ucontext)
{
    const ucontext_t *uc = (const ucontext_t *)ucontext;
    return (uint64_t)uc->uc_mcontext.pstate;
}

static inline __uint128_t *nc_sig_vreg_ptr(void *ucontext, unsigned reg)
{
    if (reg >= 32) {
        return NULL;
    }
    struct fpsimd_context *fp = (struct fpsimd_context *)nc_sig_record((const ucontext_t *)ucontext, FPSIMD_MAGIC);
    return fp ? (__uint128_t *)&fp->vregs[reg] : NULL;
}

static inline const __uint128_t *nc_sig_cvreg_ptr(const void *ucontext, unsigned reg)
{
    if (reg >= 32) {
        return NULL;
    }
    const struct fpsimd_context *fp =
        (const struct fpsimd_context *)nc_sig_record((const ucontext_t *)ucontext, FPSIMD_MAGIC);
    return fp ? (const __uint128_t *)&fp->vregs[reg] : NULL;
}

static inline bool nc_sig_is_write(const void *ucontext)
{
    const struct esr_context *esr =
        (const struct esr_context *)nc_sig_record((const ucontext_t *)ucontext, ESR_MAGIC);
    return esr && ((esr->esr >> 6) & 1u) != 0;
}

/* 若内核提供了 ESR_MAGIC 则精准校验 EC==0x24 且 DFSC==0x21，否则按 BUS_ADRALN 放行 */
static inline bool nc_sig_is_alignment_fault(const void *ucontext)
{
    const struct esr_context *esr =
        (const struct esr_context *)nc_sig_record((const ucontext_t *)ucontext, ESR_MAGIC);
    if (!esr) {
        return true;
    }
    return ((esr->esr >> 26) == 0x24u) && ((esr->esr & 0x3Fu) == 0x21u);
}

#endif

#ifdef __cplusplus
}
#endif

#endif
