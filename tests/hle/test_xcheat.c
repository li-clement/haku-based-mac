/*
 * haku-based-mac native core — 场景金手指文件（native/core/xcheat_parse.c）与名称规范化
 * （native/app/cheat_text.c）的宿主测试：.etm / .xbtf 解析、损坏文件拒绝、
 * 构建时间戳校验的 4 种机器码模式，并扫描仓库自带的全部真实金手指。
 */
#include "hle_test.h"

#include "native/app/cheat_text.h"
#include "native/core/xcheat.h"

#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <strings.h>
#include <unistd.h>

#ifndef REPO_ROOT
#define REPO_ROOT "."
#endif

static void put32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16);
    p[3] = (uint8_t)(v >> 24);
}

static uint32_t get32(const uint8_t *p)
{
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

#define BODY 0x100u

/* 合成金手指主体：+0x40 两个选项状态，+0x48 文本表，+0x60 三个 Title ID，+0x80 起为文本（各串间隔 0x10 以上） */
static void build_body(uint8_t *b, uint32_t t0, uint32_t t1, uint32_t t2)
{
    memset(b, 0, BODY);
    put32(b + 0x0A, 0x40);
    put32(b + 0x0E, 0x48);
    put32(b + 0x12, 0x60);
    put32(b + 0x16, 0x70);
    put32(b + 0x48, 0x80);
    put32(b + 0x4C, 0xA0);
    put32(b + 0x50, 0xB0);
    put32(b + 0x54, 0xC0);
    put32(b + 0x58, 0);
    put32(b + 0x60, t0);
    put32(b + 0x64, t1);
    put32(b + 0x68, t2);
    memcpy(b + 0x80, "Test Game Trainer", 18);
    memcpy(b + 0xA0, "by tester", 10);
    memcpy(b + 0xB0, "Inf Health", 11);
    memcpy(b + 0xC0, "1 Hit Kill", 11);
}

static char g_tmp[256];

static const char *write_tmp(const char *ext, const uint8_t *buf, size_t n)
{
    snprintf(g_tmp, sizeof(g_tmp), "/tmp/hle_xcheat_%d%s", (int)getpid(), ext);
    FILE *f = fopen(g_tmp, "wb");
    if (f) {
        fwrite(buf, 1, n, f);
        fclose(f);
    }
    return g_tmp;
}

static void test_etm(void)
{
    uint8_t b[BODY];
    build_body(b, 0x41430005, 0x41430006, 0);
    NcXCheat x;
    HT_CHECK(nc_xcheat_load(write_tmp(".etm", b, sizeof(b)), &x));
    HT_EQ_STR(x.name, "Test Game Trainer");
    HT_EQ_INT(x.nopts, 2);
    HT_EQ_STR(x.labels[0], "Inf Health");
    HT_EQ_STR(x.labels[1], "1 Hit Kill");
    HT_CHECK(nc_xcheat_for_title(&x, 0x41430005));
    HT_CHECK(nc_xcheat_for_title(&x, 0x41430006));
    HT_CHECK(!nc_xcheat_for_title(&x, 0x41430007));
    HT_CHECK(!nc_xcheat_for_title(&x, 0));
    nc_xcheat_free(&x);
    unlink(g_tmp);
}

/* .xbtf：按解扰的逆过程加扰（见 xcheat_parse.c 的 unscramble） */
static void scramble(uint8_t *p, uint32_t n)
{
    const uint8_t key = p[0];
    uint32_t sub = 0;
    for (uint32_t i = 4, left = n - 4; left; i++, left--) {
        p[i] = (uint8_t)((p[i] + (uint8_t)sub) ^ key);
        sub += 3 + left;
    }
    const uint8_t s = (uint8_t)(p[0x27] + p[0x2F] + p[0x37]);
    put32(p, get32(p) ^ (uint32_t)s * 0xFFFFFFu);
}

static void test_xbtf(void)
{
    uint8_t file[21 + BODY];
    memset(file, 0, sizeof(file));
    file[0] = 0x5A;
    file[1] = 0x11;
    file[2] = 0x22;
    file[3] = 0x33;
    memcpy(file + 4, "ABCDEF-123", 11);   /* 创建密钥 */
    memcpy(file + 15, "Hello", 6);        /* 滚动文本 */
    build_body(file + 21, 0x4D530051, 0, 0);
    scramble(file, sizeof(file));
    NcXCheat x;
    HT_CHECK(nc_xcheat_load(write_tmp(".xbtf", file, sizeof(file)), &x));
    HT_CHECK(x.xbtf);
    HT_EQ_STR(x.name, "Test Game Trainer");
    HT_EQ_INT(x.nopts, 2);
    HT_CHECK(nc_xcheat_for_title(&x, 0x4D530051));
    nc_xcheat_free(&x);
    unlink(g_tmp);
}

static void test_rejects(void)
{
    uint8_t b[BODY];
    NcXCheat x;
    /* 太短 */
    build_body(b, 1, 2, 3);
    HT_CHECK(!nc_xcheat_load(write_tmp(".etm", b, 0x20), &x));
    /* 文本表偏移越界 */
    build_body(b, 1, 2, 3);
    put32(b + 0x0E, 0x10000);
    HT_CHECK(!nc_xcheat_load(write_tmp(".etm", b, sizeof(b)), &x));
    /* Title ID 偏移接近 32 位上限（相加会回绕） */
    build_body(b, 1, 2, 3);
    put32(b + 0x12, 0xFFFFFFF8u);
    HT_CHECK(!nc_xcheat_load(write_tmp(".etm", b, sizeof(b)), &x));
    /* 选项状态表不在文本表之前 */
    build_body(b, 1, 2, 3);
    put32(b + 0x0A, 0x48);
    HT_CHECK(!nc_xcheat_load(write_tmp(".etm", b, sizeof(b)), &x));
    /* 文件不存在 */
    HT_CHECK(!nc_xcheat_load("/nonexistent/none.etm", &x));
    unlink(g_tmp);
}

static void test_builds(void)
{
    uint32_t t[8];
    bool checks = false;
    uint8_t b[0x200];

    /* 1. cmp dword [0x10114], K */
    memset(b, 0x90, sizeof(b));
    memcpy(b + 0x10, "\x81\x3D\x14\x01\x01\x00", 6);
    put32(b + 0x16, 0x3F123456u);
    HT_EQ_INT(nc_xcheat_builds(b, sizeof(b), t, 8, &checks), 1);
    HT_CHECK(checks);
    HT_EQ_U32(t[0], 0x3F123456u);
    HT_CHECK(nc_xcheat_for_build(b, sizeof(b), 0x3F123456u));
    HT_CHECK(!nc_xcheat_for_build(b, sizeof(b), 0x3F123457u));

    /* 2. mov edi, 0x10114; cmp dword [edi], K */
    memset(b, 0x90, sizeof(b));
    memcpy(b + 0x10, "\xBF\x14\x01\x01\x00\x81\x3F", 7);
    put32(b + 0x17, 0x40AABBCCu);
    HT_EQ_INT(nc_xcheat_builds(b, sizeof(b), t, 8, &checks), 1);
    HT_CHECK(checks);
    HT_EQ_U32(t[0], 0x40AABBCCu);

    /* 3a. mov edi, [0x10114]; cmp edi, K */
    memset(b, 0x90, sizeof(b));
    memcpy(b + 0x10, "\x8B\x3D\x14\x01\x01\x00\x81\xFF", 8);
    put32(b + 0x18, 0x3E010203u);
    HT_EQ_INT(nc_xcheat_builds(b, sizeof(b), t, 8, &checks), 1);
    HT_EQ_U32(t[0], 0x3E010203u);

    /* 3b. mov eax, [0x10114]; cmp eax, K */
    memset(b, 0x90, sizeof(b));
    memcpy(b + 0x10, "\xA1\x14\x01\x01\x00\x3D", 6);
    put32(b + 0x16, 0x3D0000FFu);
    HT_EQ_INT(nc_xcheat_builds(b, sizeof(b), t, 8, &checks), 1);
    HT_EQ_U32(t[0], 0x3D0000FFu);

    /* 4. XOR 混淆：固定 34 字节前导，循环后比较 [edi] */
    memset(b, 0x90, sizeof(b));
    const uint32_t A = 0x80, B = 0x88, C = 0xA0, want = 0x3F654321u;
    memcpy(b, "\xBF\x14\x01\x01\x00", 5);
    b[5] = 0x8D, b[6] = 0xB5;
    put32(b + 7, A);
    b[11] = 0x8D, b[12] = 0x8D;
    put32(b + 13, B);
    b[17] = 0x8D, b[18] = 0x95;
    put32(b + 19, C);
    memcpy(b + 23, "\x2B\xCE\x8B\x1D\x44\x01\x01\x00\xC1\xE9\x02", 11);
    /* 循环：mov eax,[esi]; xor eax,[edx]; xor ebx,eax; add esi,4; loop；随后 cmp [edi],K; ret */
    memcpy(b + 34, "\x8B\x06\x33\x02\x33\xD8\x83\xC6\x04\xE2\xF4\x81\x3F", 13);
    const uint32_t d1 = 0x11111111u, d2 = 0x22AA33BBu, c = 0x0F0F0F0Fu;
    put32(b + A, d1);
    put32(b + A + 4, d2);
    put32(b + C, c);
    put32(b + 47, want ^ ((d1 ^ c) ^ (d2 ^ c)));
    b[51] = 0xC3;
    HT_EQ_INT(nc_xcheat_builds(b, sizeof(b), t, 8, &checks), 1);
    HT_CHECK(checks);
    HT_EQ_U32(t[0], want);

    /* 5. 没有校验：checks 为假，任何构建都适配 */
    memset(b, 0x90, sizeof(b));
    HT_EQ_INT(nc_xcheat_builds(b, sizeof(b), t, 8, &checks), 0);
    HT_CHECK(!checks);
    HT_CHECK(nc_xcheat_for_build(b, sizeof(b), 0x3F000000u));
}

/* 扫描仓库自带的全部金手指：都能解析、都属于所在目录的 Title ID、都能读出构建校验 */
static void test_shipped(void)
{
    char root[512];
    snprintf(root, sizeof(root), "%s/cheats", REPO_ROOT);
    DIR *d = opendir(root);
    if (!d) {
        printf("SKIP shipped cheats (no %s)\n", root);
        return;
    }
    int files = 0, bad = 0, wrong_title = 0, unchecked = 0, with_times = 0;
    struct dirent *e;
    while ((e = readdir(d))) {
        if (strlen(e->d_name) != 8 || e->d_name[0] == '.') {
            continue;
        }
        char dir[600];
        snprintf(dir, sizeof(dir), "%s/%s", root, e->d_name);
        const uint32_t tid = (uint32_t)strtoul(e->d_name, NULL, 16);
        DIR *s = opendir(dir);
        struct dirent *f;
        while (s && (f = readdir(s))) {
            const size_t l = strlen(f->d_name);
            if (l < 5 || (strcasecmp(f->d_name + l - 4, ".etm") && strcasecmp(f->d_name + l - 5, ".xbtf"))) {
                continue;
            }
            char path[1100];
            snprintf(path, sizeof(path), "%s/%s", dir, f->d_name);
            files++;
            NcXCheat x;
            if (!nc_xcheat_load(path, &x)) {
                bad++;
                fprintf(stderr, "解析失败: %s\n", path);
                continue;
            }
            wrong_title += !nc_xcheat_for_title(&x, tid);
            uint32_t times[32];
            bool checks = false;
            const int n = nc_xcheat_builds(x.data, x.size, times, 32, &checks);
            if (!checks) {
                unchecked++;
                fprintf(stderr, "无构建校验: %s\n", path);
            }
            with_times += n > 0;
            nc_xcheat_free(&x);
        }
        if (s) {
            closedir(s);
        }
    }
    closedir(d);
    printf("shipped cheats: %d files, %d with build times\n", files, with_times);
    HT_CHECK(files > 900);
    HT_EQ_INT(bad, 0);
    HT_EQ_INT(wrong_title, 0);
    HT_EQ_INT(unchecked, 0);
    HT_CHECK(with_times * 100 >= files * 99);   /* 99% 以上能静态读出适配的构建 */
}

static void test_cheat_text(void)
{
    char en[200], zh[200];
    nc_cheat_text("Inf Health P1 (Rt+D)", NC_CHEAT_LANG_EN, en, sizeof(en));
    HT_EQ_STR(en, "Infinite health (player 1) (RT + down)");
    nc_cheat_text("Inf Health P1 (Rt+D)", NC_CHEAT_LANG_ZH, zh, sizeof(zh));
    HT_EQ_STR(zh, "无限生命 (玩家1) (RT + 下)");
    nc_cheat_text("1 Hit Kill", NC_CHEAT_LANG_ZH, zh, sizeof(zh));
    HT_EQ_STR(zh, "一击必杀");
    nc_cheat_text("INF AMMO", NC_CHEAT_LANG_EN, en, sizeof(en));
    HT_EQ_STR(en, "Infinite ammo");
    /* 拼写不同的同一选项，规范化后得到同一个英文名（供去重） */
    char a[200], b[200];
    nc_cheat_text("Infininte Health", NC_CHEAT_LANG_EN, a, sizeof(a));
    nc_cheat_text("Infinite Health", NC_CHEAT_LANG_EN, b, sizeof(b));
    HT_EQ_STR(a, b);
    /* 空槽位没有可显示内容 */
    nc_cheat_text("---", NC_CHEAT_LANG_ZH, zh, sizeof(zh));
    HT_EQ_STR(zh, "");
}

int main(void)
{
    HT_RUN(test_etm);
    HT_RUN(test_xbtf);
    HT_RUN(test_rejects);
    HT_RUN(test_builds);
    HT_RUN(test_shipped);
    HT_RUN(test_cheat_text);
    HT_DONE();
}
