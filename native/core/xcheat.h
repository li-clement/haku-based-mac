/*
 * haku-based-mac 原生核心 — 原版 Xbox 场景金手指文件（.etm / .xbtf Trainer）：
 * 对应 EvolutionX、XBMC4Xbox 与 Xored 启动器运行的 x86 二进制金手指，
 * 包含针对特定 Title ID 的代码与功能开关，在游戏入口前执行一次以修补游戏代码。
 */
#ifndef NATIVE_CORE_XCHEAT_H
#define NATIVE_CORE_XCHEAT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define NC_XCHEAT_MAX_OPTS 100

typedef struct NcXCheat {
    uint8_t *raw;               /* 原始文件字节（.xbtf 为解扰后内容） */
    uint8_t *data;              /* 金手指主体（.xbtf 跳过创建密钥与滚动文本后的位置） */
    uint32_t size;
    bool xbtf;
    uint32_t opts_off;          /* 选项状态表偏移（每个选项占 1 字节，0 关闭 / 1 开启） */
    int nopts;
    char name[88];              /* 金手指名称（文本表第一项） */
    char labels[NC_XCHEAT_MAX_OPTS][88];
    uint32_t title_ids[3];
} NcXCheat;

/* 读取并校验金手指文件：格式错误或损坏返回 false */
bool nc_xcheat_load(const char *path, NcXCheat *x);
void nc_xcheat_free(NcXCheat *x);
/* 判断该金手指是否适配指定的游戏 Title ID */
bool nc_xcheat_for_title(const NcXCheat *x, uint32_t title_id);

/* 扫描金手指二进制机器码以提取其校验的 XBE 构建时间戳（0x10114）。
 * 返回提取出的时间戳个数（最多 max 个）；*checks 表示文件中是否检测到构建时间戳校验逻辑。 */
int nc_xcheat_builds(const uint8_t *data, uint32_t size, uint32_t *times, int max, bool *checks);
/* 判断金手指是否适配指定的 XBE 构建时间戳（匹配、无法静态读出时间戳或无校验时返回 true） */
bool nc_xcheat_for_build(const uint8_t *data, uint32_t size, uint32_t time);

/* 注册本次运行启用的金手指文件及其开关状态串（按顺序为 '1' 开启，'0' 关闭） */
void nc_xcheat_set(const char *path, const char *states);
/* 清空已注册的运行时金手指列表 */
void nc_xcheat_reset(void);

struct NcKernel;
struct NcVm;
/* 在 XBE 加载完成后调用：为匹配的 Trainer 分配内存并串接启动桩代码，
 * 返回游戏主线程真正开始执行的地址（即启动桩地址，无匹配时返回原 entry）。 */
uint32_t nc_xcheat_install(struct NcKernel *k, struct NcVm *vm, uint32_t entry, uint32_t title_id);

#ifdef __cplusplus
}
#endif

#endif
