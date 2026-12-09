/*
 * haku-based-mac macOS 桌面前端原生菜单栏接口（Cocoa NSMenu / NSOpenPanel / NSAlert）
 */
#ifndef NATIVE_APP_MAC_MENU_H
#define NATIVE_APP_MAC_MENU_H

#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* 用户通过顶部原生菜单栏触发的动作类型 */
typedef enum NcMacMenuAction {
    NC_MENU_NONE = 0,
    NC_MENU_OPEN_ISO,
    NC_MENU_OPEN_STATE,
    NC_MENU_RESTART,
    NC_MENU_DASHBOARD,
    NC_MENU_TOGGLE_PAUSE,
    NC_MENU_TOGGLE_MUTE,
    NC_MENU_QUICKSAVE,
    NC_MENU_QUICKLOAD,
    NC_MENU_ASPECT_AUTO,
    NC_MENU_ASPECT_4_3,
    NC_MENU_ASPECT_16_9,
    NC_MENU_ASPECT_STRETCH,
    NC_MENU_TOGGLE_FXAA,
    NC_MENU_UPSCALE_BILINEAR,
    NC_MENU_UPSCALE_SGSR,
    NC_MENU_TOGGLE_FULLSCREEN,
    NC_MENU_QUIT,
} NcMacMenuAction;

/* 用于同步菜单勾选与可用状态的快照 */
typedef struct NcMacMenuState {
    bool has_game;
    bool paused;
    bool muted;
    int aspect;
    bool fxaa;
    int upscale;
    bool fullscreen;
    bool has_quicksave;
    int cheats_enabled;     /* 当前游戏已启用的金手指数 */
    int cheats_available;   /* 当前游戏可用（可见）的金手指数 */
    const char *data_dir;
} NcMacMenuState;

/* 初始化并挂载 macOS 原生顶部菜单栏（需在 SDL_Init 与窗口创建之后调用） */
void nc_mac_menu_init(const NcMacMenuState *st);

/* 在指定 NSWindow 上挂载带背景贴图与快捷按钮的默认待机封面视图 */
void nc_mac_attach_idle_view(void *ns_window);

/* 根据当前运行状态刷新菜单栏勾选标记与启用状态 */
void nc_mac_menu_sync(const NcMacMenuState *st);

/* 轮询菜单栏待处理动作（在主线程事件循环中调用） */
bool nc_mac_menu_poll(NcMacMenuAction *action, char *path_out, size_t path_cap);

/* 弹出原生文件选择框选择指定扩展名文件（exts_csv 为逗号分隔，如 "iso,xiso"） */
bool nc_mac_open_file_dialog(const char *title, const char *exts_csv, char *out, size_t out_cap);

/* 弹出原生 macOS 错误提示框（title 为主标题，detail 为详细说明） */
void nc_mac_show_error(const char *title, const char *detail);

#ifdef __cplusplus
}
#endif

#endif
