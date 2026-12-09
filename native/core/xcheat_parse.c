/*
 * haku-based-mac 原生核心 — 原版 Xbox 场景金手指文件解析与构建校验（xcheat.h）。
 *
 * 格式参考 XBMC4Xbox（xbmc/utils/Trainer.cpp）：
 *   +0x0A 选项状态表偏移
 *   +0x0E 文本偏移表偏移（依次为：金手指标题、制作信息、各选项名称，以 0 结尾）
 *   +0x12 3 个 Title ID 偏移
 *   +0x16 入口地址偏移（.xbtf 为辅助例程表偏移，入口在 +0x1A）
 * .xbtf 文件额外包含 XOR 加扰层，以及位于头部的创建密钥与滚动文本。
 */
#include "native/core/xcheat.h"

#include <stdio.h>
#include <stdlib.h>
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

static bool ends_with(const char *s, const char *ext)
{
    const size_t n = strlen(s), e = strlen(ext);
    if (n < e) {
        return false;
    }
    for (size_t i = 0; i < e; i++) {
        char c = s[n - e + i];
        c = c >= 'A' && c <= 'Z' ? (char)(c + 32) : c;
        if (c != ext[i]) {
            return false;
        }
    }
    return true;
}

/* 解扰 .xbtf 字节流：首 dword 与 3 个指定字节之和乘 0xFFFFFF 异或，
 * 随后字节依次与首字节及递增减数反解 */
static void unscramble(uint8_t *b, uint32_t n)
{
    const uint8_t s = (uint8_t)(b[0x27] + b[0x2F] + b[0x37]);
    wr32(b, rd32(b) ^ (uint32_t)s * 0xFFFFFFu);
    const uint8_t key = b[0];
    uint32_t sub = 0;
    for (uint32_t i = 4, left = n - 4; left; i++, left--) {
        b[i] ^= key;
        b[i] = (uint8_t)(b[i] - (uint8_t)sub);
        sub += 3 + left;
    }
}

/* 读取金手指主体内 off 处以 NUL 结尾的字符串（最多截断为 n 字节） */
static bool text_at(const NcXCheat *x, uint32_t off, char *out, size_t n)
{
    if (off >= x->size) {
        return false;
    }
    size_t i = 0;
    for (; i + 1 < n && off + i < x->size && x->data[off + i]; i++) {
        out[i] = (char)x->data[off + i];
    }
    out[i] = 0;
    return true;
}

bool nc_xcheat_load(const char *path, NcXCheat *x)
{
    memset(x, 0, sizeof(*x));
    FILE *f = fopen(path, "rb");
    if (!f) {
        return false;
    }
    fseek(f, 0, SEEK_END);
    const long len = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (len < 0x40 || len > (1 << 20)) {
        fclose(f);
        return false;
    }
    x->raw = malloc((size_t)len + 1);
    if (!x->raw || fread(x->raw, 1, (size_t)len, f) != (size_t)len) {
        fclose(f);
        nc_xcheat_free(x);
        return false;
    }
    fclose(f);
    x->raw[len] = 0;
    x->xbtf = ends_with(path, ".xbtf");
    x->data = x->raw;
    x->size = (uint32_t)len;
    if (x->xbtf) {
        unscramble(x->raw, (uint32_t)len);
        const size_t key = strnlen((const char *)x->raw + 4, (size_t)len - 4);
        if (key < 7 || x->raw[4 + 6] != '-' || 4 + key + 1 >= (size_t)len) {
            nc_xcheat_free(x);
            return false;
        }
        const uint8_t *t = x->raw + 4 + key + 1;
        const size_t text = strnlen((const char *)t, (size_t)len - (size_t)(t - x->raw));
        x->data = (uint8_t *)t + text + 1;
        if (x->data + 0x1E > x->raw + len) {
            nc_xcheat_free(x);
            return false;
        }
        x->size = (uint32_t)(x->raw + len - x->data);
    }
    const uint32_t texts = rd32(x->data + 0x0E), ids = rd32(x->data + 0x12);
    x->opts_off = rd32(x->data + 0x0A);
    /* 防止 ids + 12 整数溢出回绕 */
    if (texts > x->size || x->opts_off >= texts || ids > x->size - 12) {
        nc_xcheat_free(x);
        return false;
    }
    for (int i = 0; i < 3; i++) {
        x->title_ids[i] = rd32(x->data + ids + 4 * (uint32_t)i);
    }
    /* 文本表顺序：标题、作者致谢、随后为各个选项名称 */
    const uint32_t most = texts - x->opts_off + 2;
    for (uint32_t i = 0; i < most && texts + 4 * i + 4 <= x->size; i++) {
        const uint32_t off = rd32(x->data + texts + 4 * i);
        if (!off) {
            break;
        }
        char s[88];
        if (!text_at(x, off, s, sizeof(s))) {
            nc_xcheat_free(x);
            return false;
        }
        if (i == 0) {
            snprintf(x->name, sizeof(x->name), "%s", s);
        } else if (i >= 2 && x->nopts < NC_XCHEAT_MAX_OPTS) {
            snprintf(x->labels[x->nopts++], sizeof(x->labels[0]), "%s", s);
        }
    }
    return true;
}

void nc_xcheat_free(NcXCheat *x)
{
    free(x->raw);
    memset(x, 0, sizeof(*x));
}

bool nc_xcheat_for_title(const NcXCheat *x, uint32_t title_id)
{
    for (int i = 0; i < 3; i++) {
        if (title_id && x->title_ids[i] == title_id) {
            return true;
        }
    }
    return false;
}

/* ---- 零外部依赖的 x86-32 构建时间戳提取与校验 ---- */

#define TIME_VA  0x00010114u /* default.xbe 加载后内存中的时间戳地址 */
#define SAVED_VA 0x00010148u /* XOR 混淆型 Trainer 存放计算结果的暂存地址 */

typedef struct {
    uint32_t len;
    bool is_0f;
    uint8_t op;
    bool op16;
    bool addr16;
    bool has_modrm;
    uint8_t modrm;
    bool has_disp;
    uint32_t disp_off;
    uint8_t disp_sz;
    bool has_imm;
    uint32_t imm_off;
    uint8_t imm_sz;
} X86Insn;

static bool is_prefix_byte(uint8_t c, bool *op16, bool *addr16)
{
    switch (c) {
    case 0x26:
    case 0x2E:
    case 0x36:
    case 0x3E:
    case 0x64:
    case 0x65:
    case 0xF0:
    case 0xF2:
    case 0xF3:
        return true;
    case 0x66:
        *op16 = true;
        return true;
    case 0x67:
        *addr16 = true;
        return true;
    default:
        return false;
    }
}

/* 轻量级 32 位 x86 指令解码器：提取前缀、主操作码、ModRM、位移及立即数位置 */
static bool x86_decode(const uint8_t *b, uint32_t n, uint32_t at, X86Insn *in)
{
    memset(in, 0, sizeof(*in));
    if (at >= n) {
        return false;
    }
    uint32_t p = at;
    uint32_t limit = at + 15 < n ? at + 15 : n;
    while (p < limit && is_prefix_byte(b[p], &in->op16, &in->addr16)) {
        p++;
    }
    if (p >= limit) {
        return false;
    }
    const uint8_t op_sz = in->op16 ? 2 : 4;
    const uint8_t addr_sz = in->addr16 ? 2 : 4;

    uint8_t op = b[p++];
    if (op == 0x0F) {
        if (p >= limit) {
            return false;
        }
        in->is_0f = true;
        op = b[p++];
    }
    in->op = op;

    bool has_modrm = false;
    uint8_t imm_sz = 0;
    uint8_t moffs_sz = 0;

    if (!in->is_0f) {
        if (op <= 0x3F) {
            const uint8_t low = op & 7;
            if (low <= 3) {
                has_modrm = true;
            } else if (low == 4) {
                imm_sz = 1;
            } else if (low == 5) {
                imm_sz = op_sz;
            }
        } else if (op >= 0x40 && op <= 0x61) {
            /* 单字节寄存器与 PUSHA/POPA */
        } else if (op == 0x62 || op == 0x63) {
            has_modrm = true;
        } else if (op == 0x68) {
            imm_sz = op_sz;
        } else if (op == 0x69) {
            has_modrm = true;
            imm_sz = op_sz;
        } else if (op == 0x6A) {
            imm_sz = 1;
        } else if (op == 0x6B) {
            has_modrm = true;
            imm_sz = 1;
        } else if (op >= 0x6C && op <= 0x6F) {
            /* INS/OUTS */
        } else if (op >= 0x70 && op <= 0x7F) {
            imm_sz = 1;
        } else if (op == 0x80 || op == 0x82 || op == 0x83) {
            has_modrm = true;
            imm_sz = 1;
        } else if (op == 0x81) {
            has_modrm = true;
            imm_sz = op_sz;
        } else if (op >= 0x84 && op <= 0x8F) {
            has_modrm = true;
        } else if (op >= 0x90 && op <= 0x9F) {
            if (op == 0x9A) {
                imm_sz = (uint8_t)(2 + op_sz);
            }
        } else if (op >= 0xA0 && op <= 0xA3) {
            moffs_sz = addr_sz;
        } else if (op >= 0xA4 && op <= 0xAF) {
            if (op == 0xA8) {
                imm_sz = 1;
            } else if (op == 0xA9) {
                imm_sz = op_sz;
            }
        } else if (op >= 0xB0 && op <= 0xB7) {
            imm_sz = 1;
        } else if (op >= 0xB8 && op <= 0xBF) {
            imm_sz = op_sz;
        } else if (op == 0xC0 || op == 0xC1 || op == 0xC6) {
            has_modrm = true;
            imm_sz = 1;
        } else if (op == 0xC2 || op == 0xCA) {
            imm_sz = 2;
        } else if (op == 0xC4 || op == 0xC5) {
            has_modrm = true;
        } else if (op == 0xC7) {
            has_modrm = true;
            imm_sz = op_sz;
        } else if (op == 0xC8) {
            imm_sz = 3;
        } else if (op == 0xCD) {
            imm_sz = 1;
        } else if (op >= 0xD0 && op <= 0xD3) {
            has_modrm = true;
        } else if (op == 0xD4 || op == 0xD5) {
            imm_sz = 1;
        } else if (op >= 0xD8 && op <= 0xDF) {
            has_modrm = true;
        } else if (op >= 0xE0 && op <= 0xE7) {
            imm_sz = 1;
        } else if (op == 0xE8 || op == 0xE9) {
            imm_sz = op_sz;
        } else if (op == 0xEA) {
            imm_sz = (uint8_t)(2 + op_sz);
        } else if (op == 0xEB) {
            imm_sz = 1;
        } else if (op == 0xF6 || op == 0xF7 || op == 0xFE || op == 0xFF) {
            has_modrm = true;
        }
    } else {
        if (op >= 0x80 && op <= 0x8F) {
            imm_sz = op_sz;
        } else if (op == 0x05 || op == 0x06 || op == 0x07 || op == 0x08 || op == 0x09 || op == 0x0B ||
                   (op >= 0x30 && op <= 0x33) || op == 0x77 || op == 0xA0 || op == 0xA1 || op == 0xA2 ||
                   op == 0xA8 || op == 0xA9 || op == 0xAA || (op >= 0xC8 && op <= 0xCF)) {
            /* 无 ModRM 的 0F 指令 */
        } else {
            has_modrm = true;
            if (op == 0xA4 || op == 0xAC || op == 0xBA || op == 0xC2 || (op >= 0xC4 && op <= 0xC6) ||
                (op >= 0x70 && op <= 0x73)) {
                imm_sz = 1;
            }
        }
    }

    if (has_modrm) {
        if (p >= limit) {
            return false;
        }
        const uint8_t m = b[p++];
        const uint8_t mod = (m >> 6) & 3;
        const uint8_t rm = m & 7;
        in->has_modrm = true;
        in->modrm = m;

        if (!in->is_0f && (op == 0xF6 || op == 0xF7)) {
            const uint8_t ext = (m >> 3) & 7;
            if (ext == 0 || ext == 1) {
                imm_sz = (op == 0xF6) ? 1 : op_sz;
            }
        }

        if (!in->addr16) {
            if (mod != 3 && rm == 4) {
                if (p >= limit) {
                    return false;
                }
                const uint8_t sib = b[p++];
                if (mod == 0 && (sib & 7) == 5) {
                    in->has_disp = true;
                    in->disp_off = p;
                    in->disp_sz = 4;
                    p += 4;
                }
            } else if (mod == 0 && rm == 5) {
                in->has_disp = true;
                in->disp_off = p;
                in->disp_sz = 4;
                p += 4;
            }
            if (mod == 1) {
                in->has_disp = true;
                in->disp_off = p;
                in->disp_sz = 1;
                p += 1;
            } else if (mod == 2) {
                in->has_disp = true;
                in->disp_off = p;
                in->disp_sz = 4;
                p += 4;
            }
        } else {
            if (mod == 0 && rm == 6) {
                in->has_disp = true;
                in->disp_off = p;
                in->disp_sz = 2;
                p += 2;
            } else if (mod == 1) {
                in->has_disp = true;
                in->disp_off = p;
                in->disp_sz = 1;
                p += 1;
            } else if (mod == 2) {
                in->has_disp = true;
                in->disp_off = p;
                in->disp_sz = 2;
                p += 2;
            }
        }
    } else if (moffs_sz) {
        in->has_disp = true;
        in->disp_off = p;
        in->disp_sz = moffs_sz;
        p += moffs_sz;
    }

    if (imm_sz) {
        in->has_imm = true;
        in->imm_off = p;
        in->imm_sz = imm_sz;
        p += imm_sz;
    }

    if (p > limit || p > n) {
        return false;
    }
    in->len = p - at;
    return in->len > 0;
}

static bool insn_names_va(const uint8_t *b, const X86Insn *in, uint32_t va)
{
    if (in->has_disp && in->disp_sz == 4 && rd32(b + in->disp_off) == va) {
        return true;
    }
    if (in->has_imm && in->imm_sz == 4 && rd32(b + in->imm_off) == va) {
        return true;
    }
    return false;
}

static bool insn_is_abs_mem32(const uint8_t *b, const X86Insn *in, uint32_t va)
{
    if (!in->has_modrm || in->addr16) {
        return false;
    }
    return (in->modrm & 0xC7) == 0x05 && in->has_disp && in->disp_sz == 4 && rd32(b + in->disp_off) == va;
}

/* 判断指令是否为 cmp <目标>, imm32 并提取其 32 位立即数 */
static bool insn_cmp_imm32(const uint8_t *b, const X86Insn *in, uint32_t *imm)
{
    if (in->is_0f || in->op16 || !in->has_imm || in->imm_sz != 4) {
        return false;
    }
    if (in->op == 0x3D) {
        *imm = rd32(b + in->imm_off);
        return true;
    }
    if (in->op == 0x81 && in->has_modrm && ((in->modrm >> 3) & 7) == 7) {
        *imm = rd32(b + in->imm_off);
        return true;
    }
    return false;
}

/* 合理的时间戳范围：2000 年至 2007 年（涵盖初代 Xbox 生命周期） */
static bool plausible(uint32_t t)
{
    return t >= 0x3A000000u && t < 0x47000000u;
}

static void add_time(uint32_t t, uint32_t *times, int max, int *n)
{
    for (int i = 0; i < *n; i++) {
        if (times[i] == t) {
            return;
        }
    }
    if (*n < max) {
        times[(*n)++] = t;
    }
}

int nc_xcheat_builds(const uint8_t *b, uint32_t size, uint32_t *times, int max, bool *checks)
{
    int n = 0;
    bool found = false;

    /* 1. 明文检查：cmp dword [0x10114], K；或 mov reg, [0x10114] / 0x10114
     * 并在随后 3 条指令内对 reg 或 [reg] 执行 cmp */
    for (uint32_t k = 0; k + 4 <= size; k++) {
        if (rd32(b + k) != TIME_VA) {
            continue;
        }
        for (uint32_t back = 1; back < 8 && back <= k; back++) {
            X86Insn i0;
            if (!x86_decode(b, size, k - back, &i0) || i0.len <= back || !insn_names_va(b, &i0, TIME_VA)) {
                continue;
            }
            uint32_t imm = 0;
            if (!i0.is_0f && i0.op == 0x81 && insn_is_abs_mem32(b, &i0, TIME_VA)) {
                if (insn_cmp_imm32(b, &i0, &imm)) {
                    found = true;
                    if (plausible(imm)) {
                        add_time(imm, times, max, &n);
                    }
                }
                break;
            }
            /* 提取目标 32 位通用寄存器索引 (0=EAX..7=EDI, 排除 4=ESP) */
            int reg = -1;
            if (!i0.is_0f && !i0.op16) {
                if (i0.op == 0xA1) {
                    reg = 0;
                } else if (i0.op >= 0xB8 && i0.op <= 0xBF) {
                    reg = (int)(i0.op - 0xB8);
                } else if (i0.op == 0x8B && i0.has_modrm) {
                    reg = (int)((i0.modrm >> 3) & 7);
                }
            }
            if (reg < 0 || reg == 4) {
                continue;
            }
            uint32_t at = k - back + i0.len;
            for (int j = 0; j < 3; j++) {
                X86Insn nx;
                if (!x86_decode(b, size, at, &nx)) {
                    break;
                }
                at += nx.len;
                bool of_reg = false;
                if (!nx.is_0f && !nx.op16) {
                    if (nx.op == 0x3D && reg == 0) {
                        of_reg = true;
                    } else if (nx.op == 0x81 && nx.has_modrm && ((nx.modrm >> 3) & 7) == 7) {
                        const uint8_t mod = (nx.modrm >> 6) & 3;
                        const uint8_t rm = nx.modrm & 7;
                        if (mod == 3 && rm == (uint8_t)reg) {
                            of_reg = true; /* cmp reg, imm32 */
                        } else if (mod == 0 && rm == (uint8_t)reg && reg != 5) {
                            of_reg = true; /* cmp dword [reg], imm32 */
                        } else if (mod == 1 && rm == 5 && reg == 5 && nx.has_disp && nx.disp_sz == 1 &&
                                   b[nx.disp_off] == 0) {
                            of_reg = true; /* cmp dword [ebp+0], imm32 */
                        }
                    }
                }
                if (of_reg && insn_cmp_imm32(b, &nx, &imm)) {
                    found = true;
                    if (plausible(imm)) {
                        add_time(imm, times, max, &n);
                    }
                    break;
                }
            }
            break;
        }
    }

    /* 2. XOR 混淆检查：匹配固定 34 字节前导序列，并在循环后的首个条件跳转前找出比较常量 K */
    static const uint8_t head[5] = {0xBF, 0x14, 0x01, 0x01, 0x00};
    for (uint32_t k = 0; k + 43 <= size; k++) {
        if (memcmp(b + k, head, 5) || b[k + 5] != 0x8D || b[k + 6] != 0xB5 || b[k + 11] != 0x8D ||
            b[k + 12] != 0x8D || b[k + 17] != 0x8D || b[k + 18] != 0x95 ||
            memcmp(b + k + 23, "\x2B\xCE\x8B\x1D\x44\x01\x01\x00\xC1\xE9\x02", 11)) {
            continue;
        }
        found = true;
        const uint32_t A = rd32(b + k + 7), B = rd32(b + k + 13), C = rd32(b + k + 19);
        if (B < A || B > size || C + 4 > size) {
            continue;
        }
        bool have_k = false;
        uint32_t K = 0, at = k + 34;
        const uint32_t stop = at + 96 < size ? at + 96 : size;
        X86Insn in;
        while (at < stop && x86_decode(b, stop, at, &in)) {
            at += in.len;
            uint32_t imm = 0;
            if (!in.is_0f && in.op == 0x81 && in.has_modrm && ((in.modrm >> 3) & 7) == 7) {
                const bool is_edi = in.modrm == 0x3F;
                const bool is_saved = insn_is_abs_mem32(b, &in, SAVED_VA);
                if ((is_edi || is_saved) && insn_cmp_imm32(b, &in, &imm)) {
                    K = imm;
                    have_k = true;
                }
            }
            if (!in.is_0f) {
                if (in.op == 0xC2 || in.op == 0xC3 || in.op == 0xCA || in.op == 0xCB || in.op == 0xE9 ||
                    in.op == 0xEB || (in.op >= 0x70 && in.op <= 0x7F)) {
                    break;
                }
                if (in.op == 0xFF && in.has_modrm && ((in.modrm >> 3) & 7) == 4) {
                    break; /* jmp r/m32 */
                }
            } else if (in.op >= 0x80 && in.op <= 0x8F) {
                break;
            }
        }
        if (!have_k) {
            continue;
        }
        uint32_t x = 0;
        for (uint32_t a = A; a + 4 <= B; a += 4) {
            x ^= rd32(b + a) ^ rd32(b + C);
        }
        if (plausible(K ^ x)) {
            add_time(K ^ x, times, max, &n);
        }
    }

    if (checks) {
        *checks = found;
    }
    return n;
}

bool nc_xcheat_for_build(const uint8_t *data, uint32_t size, uint32_t time)
{
    uint32_t t[32];
    bool checks = false;
    const int n = nc_xcheat_builds(data, size, t, 32, &checks);
    for (int i = 0; i < n; i++) {
        if (t[i] == time) {
            return true;
        }
    }
    return n == 0;
}
