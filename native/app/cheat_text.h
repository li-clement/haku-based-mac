/*
 * haku-based-mac — 金手指名称规范化与多语言翻译（cheat_text.c）：
 * 将场景金手指作者随手写的选项名（"Inf Health"、"INF HEALTH P1"、"1 Hit Kill (Rt+D)" 等）
 * 展开缩写、修正拼写、统一大小写，并在已知词条时翻译为界面语言。
 */
#ifndef NATIVE_APP_CHEAT_TEXT_H
#define NATIVE_APP_CHEAT_TEXT_H

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* 界面语言（顺序与翻译表下标一致，NC_CHEAT_LANG_EN 为不翻译的规范英文） */
enum NcCheatLang {
    NC_CHEAT_LANG_EN,
    NC_CHEAT_LANG_ES,
    NC_CHEAT_LANG_FR,
    NC_CHEAT_LANG_DE,
    NC_CHEAT_LANG_IT,
    NC_CHEAT_LANG_PT,
    NC_CHEAT_LANG_RU,
    NC_CHEAT_LANG_PL,
    NC_CHEAT_LANG_JA,
    NC_CHEAT_LANG_ZH,
    NC_CHEAT_LANG_KO,
    NC_CHEAT_LANG_COUNT
};

/* raw 为金手指文件中的原始选项标签；输出到 out（最多 n 字节）。
 * 标签无可显示内容时输出空串。 */
void nc_cheat_text(const char *raw, int lang, char *out, size_t n);

#ifdef __cplusplus
}
#endif

#endif
