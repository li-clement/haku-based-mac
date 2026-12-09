/*
 * haku-based-mac macOS 桌面前端 — 金手指管理器（纯 C 业务逻辑，供 mac_main.c / mac_menu.m 使用）：
 * 1. 读取光盘 default.xbe 元数据（Title ID / 版本 / 区域 / 构建时间 / 游戏名）；
 * 2. 扫描内置与用户目录中的 .etm / .xbtf 场景金手指（启动补丁）以及 mods/<key>/cheats.txt（实时内存代码）；
 * 3. 按构建时间戳筛选适配本光盘的金手指，名称规范化并翻译为中文；
 * 4. 每个游戏的启用状态持久化到 <数据目录>/cheats_cfg/<TITLE_ID>.<VERSION>.cfg；
 * 5. 启动前把启用的金手指交给核心（nc_xcheat_set / nc_mods_set_manifest），游戏中实时代码可即时开关。
 */
#ifndef NATIVE_APP_MAC_CHEATS_H
#define NATIVE_APP_MAC_CHEATS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct NcMacDiscMeta {
    bool valid;
    uint32_t title_id;
    uint32_t version;
    uint32_t regions;
    uint32_t build_time;
    char game_key[32];      /* 形如 54430006.6 */
    char title_name[128];
} NcMacDiscMeta;

typedef enum NcMacCheatKind {
    NC_MAC_CHEAT_XCHEAT = 0,    /* .etm / .xbtf：游戏入口前运行，改动需重启生效 */
    NC_MAC_CHEAT_TEXT = 1,      /* cheats.txt：每个 vblank 实时写内存，可即时开关 */
} NcMacCheatKind;

typedef struct NcMacCheatItem {
    NcMacCheatKind kind;
    char display_name[160];     /* 规范化并翻译后的显示名 */
    char english_name[160];     /* 规范化英文名（去重与搜索） */
    char raw_name[128];         /* 原始标签 */
    char source_name[160];      /* Trainer 标题或 "cheats.txt" */
    char rel_file[256];         /* xcheat: cheats/<TID>/<file>；text: cheats.txt */
    char abs_path[512];         /* xcheat 的绝对路径 */
    char detail[256];           /* 文件名或 note */
    int opt_idx, opt_total;     /* xcheat 的选项序号与选项总数 */
    int core_index;             /* text 在核心中的序号，未载入为 -1 */
    int rank;                   /* 2 精确匹配本光盘构建，1 未读出时间戳，0 为其他构建所做 */
    bool enabled, dup, left, visible;
} NcMacCheatItem;

/* 记录数据目录与内置目录（data_dir 即 ~/Library/Application Support/haku-based-mac；
 * exe_path 为可执行文件路径；override_cheats_dir 可为 NULL） */
void nc_mac_cheats_init(const char *data_dir, const char *exe_path, const char *override_cheats_dir);

/* 用户金手指目录（不存在则创建），用于“在 Finder 中打开” */
const char *nc_mac_cheats_user_dir(void);

/* 启动前调用：读取光盘信息、载入配置、扫描并把启用项交给核心。
 * cli_xcheats 为命令行 xcheat= 的值（不含前缀），cli_cheats 为 cheat= 的值，cli_has_mods 表示命令行已指定 mods=。
 * 返回是否有任何金手指处于启用状态。 */
bool nc_mac_cheats_prepare_boot(int disc_fd, const char *const *cli_xcheats, int n_cli_xcheats,
                                const char *const *cli_cheats, int n_cli_cheats, bool cli_has_mods);

const NcMacDiscMeta *nc_mac_cheats_disc_meta(void);
int nc_mac_cheats_item_count(void);                 /* 可见项个数 */
const NcMacCheatItem *nc_mac_cheats_item_at(int visible_index);
int nc_mac_cheats_enabled_count(void);              /* 所有已启用项（含不可见） */
bool nc_mac_cheats_needs_restart(void);             /* 启动补丁的选择与本次启动时不同 */
bool nc_mac_cheats_toggle(int visible_index);       /* 翻转并持久化；返回新状态 */
void nc_mac_cheats_disable_all(void);

/* 导入 .etm / .xbtf 到用户金手指目录；成功返回 true 并在 summary 给出说明 */
bool nc_mac_cheats_import_file(const char *src_path, char *summary, size_t summary_cap, char *err, size_t err_cap);

#ifdef __cplusplus
}
#endif

#endif
