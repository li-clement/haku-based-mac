/*
 * haku-based-mac macOS 桌面前端 — 金手指管理器实现（mac_cheats.h）。
 */
#include "native/app/mac_cheats.h"

#include "native/app/cheat_text.h"
#include "native/core/cheats.h"
#include "native/core/mods.h"
#include "native/core/nc.h"
#include "native/core/xcheat.h"
#include "native/core/xdvdfs.h"

#include <ctype.h>
#include <stdarg.h>
#include <dirent.h>
#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

#define MAX_ITEMS 768
#define MAX_CFG   256

typedef struct {
    char rel[256];
    char states[NC_XCHEAT_MAX_OPTS + 1];
} CfgX;

static char g_data[PATH_MAX];
static char g_user_cheats[PATH_MAX], g_user_mods[PATH_MAX], g_cfg_dir[PATH_MAX], g_manifest[PATH_MAX];
static char g_builtin_cheats[PATH_MAX], g_builtin_mods[PATH_MAX];
static char g_cfg_path[PATH_MAX];

static NcMacDiscMeta g_meta;
static NcMacCheatItem g_items[MAX_ITEMS];
static int g_n, g_ntext;
static int g_vis[MAX_ITEMS], g_nvis;

static CfgX g_cfgx[MAX_CFG];
static int g_ncfgx;
static char g_cfg_text[MAX_CFG][128];
static int g_ncfg_text;

static char g_boot_sig[8192];

/* ------------------------------------------------------------ 通用工具 */

static bool is_dir(const char *p)
{
    struct stat st;
    return stat(p, &st) == 0 && S_ISDIR(st.st_mode);
}

static bool is_file(const char *p)
{
    struct stat st;
    return stat(p, &st) == 0 && S_ISREG(st.st_mode);
}

static bool mkdir_p(const char *path)
{
    char buf[PATH_MAX];
    snprintf(buf, sizeof(buf), "%s", path);
    for (char *p = buf + 1; *p; p++) {
        if (*p == '/') {
            *p = 0;
            if (mkdir(buf, 0775) != 0 && errno != EEXIST) {
                return false;
            }
            *p = '/';
        }
    }
    return mkdir(buf, 0775) == 0 || errno == EEXIST;
}

static char *trim(char *s)
{
    while (*s == ' ' || *s == '\t') {
        s++;
    }
    size_t n = strlen(s);
    while (n && (s[n - 1] == '\n' || s[n - 1] == '\r' || s[n - 1] == ' ' || s[n - 1] == '\t')) {
        s[--n] = 0;
    }
    return s;
}

static bool has_ext(const char *name, const char *ext)
{
    const size_t n = strlen(name), e = strlen(ext);
    return n > e && strcasecmp(name + n - e, ext) == 0;
}

static uint32_t rd32(const uint8_t *p)
{
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

/* 第一个存在的候选目录写入 out */
static void pick_dir(char *out, size_t cap, const char *const *cands, int n)
{
    out[0] = 0;
    for (int i = 0; i < n; i++) {
        if (cands[i] && cands[i][0] && is_dir(cands[i])) {
            if (!realpath(cands[i], out)) {
                snprintf(out, cap, "%s", cands[i]);
            }
            return;
        }
    }
}

/* ------------------------------------------------------------ 初始化 */

void nc_mac_cheats_init(const char *data_dir, const char *exe_path, const char *override_cheats_dir)
{
    snprintf(g_data, sizeof(g_data), "%s", data_dir ? data_dir : ".");
    snprintf(g_user_cheats, sizeof(g_user_cheats), "%s/cheats", g_data);
    snprintf(g_user_mods, sizeof(g_user_mods), "%s/mods", g_data);
    snprintf(g_cfg_dir, sizeof(g_cfg_dir), "%s/cheats_cfg", g_data);
    snprintf(g_manifest, sizeof(g_manifest), "%s/mods_run.txt", g_data);

    char exe_dir[PATH_MAX] = ".";
    if (exe_path && exe_path[0]) {
        snprintf(exe_dir, sizeof(exe_dir), "%s", exe_path);
        char *slash = strrchr(exe_dir, '/');
        if (slash) {
            *slash = 0;
        }
    }
    char c[6][PATH_MAX];
    const char *cand[6];
    int n = 0;
    cand[n++] = override_cheats_dir;
    cand[n++] = getenv("HAKU_BASED_MAC_CHEATS_DIR");
    snprintf(c[2], sizeof(c[2]), "%s/../Resources/cheats", exe_dir);
    cand[n++] = c[2];
    snprintf(c[3], sizeof(c[3]), "%s/cheats", exe_dir);
    cand[n++] = c[3];
    snprintf(c[4], sizeof(c[4]), "%s/../../cheats", exe_dir);
    cand[n++] = c[4];
    pick_dir(g_builtin_cheats, sizeof(g_builtin_cheats), cand, n);

    char m[4][PATH_MAX];
    const char *mc[4];
    n = 0;
    mc[n++] = getenv("HAKU_BASED_MAC_MODS_DIR");
    snprintf(m[1], sizeof(m[1]), "%s/../Resources/mods", exe_dir);
    mc[n++] = m[1];
    snprintf(m[2], sizeof(m[2]), "%s/mods", exe_dir);
    mc[n++] = m[2];
    snprintf(m[3], sizeof(m[3]), "%s/../../mods", exe_dir);
    mc[n++] = m[3];
    pick_dir(g_builtin_mods, sizeof(g_builtin_mods), mc, n);
    nc_log("haku-based-mac-app", "金手指目录: 内置=%s 用户=%s", g_builtin_cheats[0] ? g_builtin_cheats : "(无)",
           g_user_cheats);
}

const char *nc_mac_cheats_user_dir(void)
{
    mkdir_p(g_user_cheats);
    return g_user_cheats;
}

/* ------------------------------------------------------------ 光盘元数据 */

static void read_meta(int disc_fd)
{
    memset(&g_meta, 0, sizeof(g_meta));
    const int fd = disc_fd >= 0 ? dup(disc_fd) : -1;
    if (fd < 0) {
        return;
    }
    NcDisc d;
    memset(&d, 0, sizeof(d));
    if (!nc_disc_open(&d, fd)) {
        close(fd);
        return;
    }
    NcDiscFile f;
    uint8_t h[0x1000];
    if (nc_disc_find(&d, "default.xbe", &f) && f.size >= sizeof(h) && nc_disc_read(&d, &f, 0, h, sizeof(h)) &&
        !memcmp(h, "XBEH", 4)) {
        const uint32_t base = rd32(h + 0x104), cert = rd32(h + 0x118);
        const uint32_t c = cert - base;
        if (cert >= base && c + 0xB0 <= sizeof(h)) {
            g_meta.title_id = rd32(h + c + 8);
            g_meta.regions = rd32(h + c + 0xA0);
            g_meta.version = rd32(h + c + 0xAC);
            g_meta.build_time = rd32(h + 0x114);
            for (int i = 0; i < 40 && (size_t)(c + 0xC + 2 * i + 2) <= sizeof(h); i++) {
                const unsigned ch = h[c + 0xC + 2 * i] | (unsigned)h[c + 0xC + 2 * i + 1] << 8;
                if (!ch) {
                    break;
                }
                g_meta.title_name[i] = ch < 0x80 ? (char)ch : '?';
            }
            snprintf(g_meta.game_key, sizeof(g_meta.game_key), "%08X.%u", g_meta.title_id, g_meta.version);
            g_meta.valid = true;
        }
    }
    nc_disc_close(&d);
}

/* ------------------------------------------------------------ 配置读写 */

static void cfg_load(void)
{
    g_ncfgx = 0;
    g_ncfg_text = 0;
    if (!g_cfg_path[0]) {
        return;
    }
    FILE *fp = fopen(g_cfg_path, "r");
    if (!fp) {
        return;
    }
    char raw[1024];
    while (fgets(raw, sizeof(raw), fp)) {
        char *line = trim(raw);
        if (!strncmp(line, "xcheat=", 7) && g_ncfgx < MAX_CFG) {
            char *bar = strrchr(line + 7, '|');
            if (!bar) {
                continue;
            }
            *bar = 0;
            snprintf(g_cfgx[g_ncfgx].rel, sizeof(g_cfgx[0].rel), "%s", line + 7);
            snprintf(g_cfgx[g_ncfgx].states, sizeof(g_cfgx[0].states), "%s", bar + 1);
            g_ncfgx++;
        } else if (!strncmp(line, "cheat=", 6) && g_ncfg_text < MAX_CFG) {
            snprintf(g_cfg_text[g_ncfg_text++], sizeof(g_cfg_text[0]), "%s", line + 6);
        }
    }
    fclose(fp);
}

static const char *cfg_states(const char *rel)
{
    for (int i = 0; i < g_ncfgx; i++) {
        if (!strcmp(g_cfgx[i].rel, rel)) {
            return g_cfgx[i].states;
        }
    }
    return "";
}

static bool cfg_text_on(const char *name)
{
    for (int i = 0; i < g_ncfg_text; i++) {
        if (!strcasecmp(g_cfg_text[i], name)) {
            return true;
        }
    }
    return false;
}

/* 按当前各项的启用状态写回配置文件 */
static void cfg_save(void)
{
    if (!g_cfg_path[0]) {
        return;
    }
    mkdir_p(g_cfg_dir);
    FILE *fp = fopen(g_cfg_path, "w");
    if (!fp) {
        nc_log("haku-based-mac-app", "金手指配置写入失败: %s", g_cfg_path);
        return;
    }
    fprintf(fp, "# haku-based-mac 金手指配置 (%s)\n", g_meta.game_key);
    for (int i = 0; i < g_n; i++) {
        const NcMacCheatItem *it = &g_items[i];
        if (it->kind == NC_MAC_CHEAT_TEXT) {
            if (it->enabled) {
                fprintf(fp, "cheat=%s\n", it->raw_name);
            }
            continue;
        }
        /* 同一文件只写一次，由其第一个选项触发 */
        bool first = true;
        for (int j = 0; j < i; j++) {
            if (g_items[j].kind == NC_MAC_CHEAT_XCHEAT && !strcmp(g_items[j].rel_file, it->rel_file)) {
                first = false;
                break;
            }
        }
        if (!first) {
            continue;
        }
        char states[NC_XCHEAT_MAX_OPTS + 1];
        memset(states, '0', sizeof(states));
        int total = it->opt_total < NC_XCHEAT_MAX_OPTS ? it->opt_total : NC_XCHEAT_MAX_OPTS;
        bool any = false;
        for (int j = 0; j < g_n; j++) {
            const NcMacCheatItem *o = &g_items[j];
            if (o->kind == NC_MAC_CHEAT_XCHEAT && !strcmp(o->rel_file, it->rel_file) && o->opt_idx < total) {
                states[o->opt_idx] = o->enabled ? '1' : '0';
                any |= o->enabled;
            }
        }
        states[total] = 0;
        if (any) {
            fprintf(fp, "xcheat=%s|%s\n", it->rel_file, states);
        }
    }
    fclose(fp);
}

/* ------------------------------------------------------------ 扫描 */

static void apply_names(NcMacCheatItem *it)
{
    nc_cheat_text(it->raw_name, NC_CHEAT_LANG_EN, it->english_name, sizeof(it->english_name));
    nc_cheat_text(it->raw_name, NC_CHEAT_LANG_ZH, it->display_name, sizeof(it->display_name));
    if (!it->display_name[0] && it->kind == NC_MAC_CHEAT_TEXT) {
        snprintf(it->display_name, sizeof(it->display_name), "%s", it->raw_name);
        snprintf(it->english_name, sizeof(it->english_name), "%s", it->raw_name);
    }
}

static bool cli_match_name(const char *const *list, int n, const char *name)
{
    for (int i = 0; i < n; i++) {
        if (!strcasecmp(list[i], name) || !strcmp(list[i], "*")) {
            return true;
        }
    }
    return false;
}

/* 解析一个 cheats.txt，把条目加入列表；out 非空时同步写入核心清单 */
static void scan_text_file(const char *path, FILE *out, const char *const *cli, int ncli)
{
    FILE *fp = fopen(path, "r");
    if (!fp) {
        return;
    }
    char raw[1024], name[128] = "", note[256] = "", code[64][256];
    int ncode = 0;
    bool once = false;
    for (bool more = true; more;) {
        char *line = NULL;
        more = fgets(raw, sizeof(raw), fp) != NULL;
        if (more) {
            line = trim(raw);
            if (!line[0] || line[0] == '#') {
                continue;
            }
        }
        const size_t len = line ? strlen(line) : 0;
        const bool head = line && line[0] == '[' && line[len - 1] == ']';
        if ((head || !more) && name[0] && g_n < MAX_ITEMS) {
            bool dup = false;
            for (int i = 0; i < g_ntext; i++) {
                dup |= !strcasecmp(g_items[i].raw_name, name);
            }
            if (!dup) {
                NcMacCheatItem *it = &g_items[g_n];
                memset(it, 0, sizeof(*it));
                it->kind = NC_MAC_CHEAT_TEXT;
                snprintf(it->raw_name, sizeof(it->raw_name), "%s", name);
                snprintf(it->source_name, sizeof(it->source_name), "cheats.txt");
                snprintf(it->rel_file, sizeof(it->rel_file), "cheats.txt");
                snprintf(it->detail, sizeof(it->detail), "%s", note);
                it->core_index = -1;
                it->rank = 2;
                it->enabled = cfg_text_on(name) || cli_match_name(cli, ncli, name);
                apply_names(it);
                if (out) {
                    fprintf(out, "cheat\t%d\t%d\t%s\n", it->enabled ? 1 : 0, once ? 1 : 0, name);
                    for (int i = 0; i < ncode; i++) {
                        fprintf(out, "code\t%s\n", code[i]);
                    }
                    it->core_index = g_ntext;
                }
                g_ntext++;
                g_n++;
            }
        }
        if (!more) {
            break;
        }
        if (head) {
            line[len - 1] = 0;
            snprintf(name, sizeof(name), "%s", trim(line + 1));
            note[0] = 0;
            ncode = 0;
            once = false;
            continue;
        }
        if (!name[0]) {
            continue;
        }
        if (!strncasecmp(line, "note:", 5)) {
            snprintf(note, sizeof(note), "%s", trim(line + 5));
        } else if (!strcasecmp(line, "once")) {
            once = true;
        } else if (ncode < 64) {
            snprintf(code[ncode++], sizeof(code[0]), "%s", line);
        }
    }
    fclose(fp);
}

/* 扫描一个根目录下 <TID8> 子目录中的 .etm / .xbtf */
static void scan_xcheat_root(const char *root)
{
    if (!root[0]) {
        return;
    }
    char dir[PATH_MAX];
    snprintf(dir, sizeof(dir), "%s/%08X", root, g_meta.title_id);
    DIR *d = opendir(dir);
    if (!d) {
        return;
    }
    struct dirent *e;
    while ((e = readdir(d))) {
        if (!(has_ext(e->d_name, ".etm") || has_ext(e->d_name, ".xbtf"))) {
            continue;
        }
        char rel[256];
        snprintf(rel, sizeof(rel), "cheats/%08X/%s", g_meta.title_id, e->d_name);
        bool dup = false;
        for (int i = g_ntext; i < g_n; i++) {
            dup |= !strcasecmp(g_items[i].rel_file, rel);
        }
        char full[PATH_MAX + 300];
        snprintf(full, sizeof(full), "%s/%s", dir, e->d_name);
        NcXCheat x;
        if (dup || !nc_xcheat_load(full, &x)) {
            continue;
        }
        if (nc_xcheat_for_title(&x, g_meta.title_id)) {
            uint32_t builds[32];
            bool checks = false;
            const int nb = nc_xcheat_builds(x.data, x.size, builds, 32, &checks);
            const bool other = g_meta.build_time && !nc_xcheat_for_build(x.data, x.size, g_meta.build_time);
            const char *st = cfg_states(rel);
            for (int o = 0; o < x.nopts && g_n < MAX_ITEMS; o++) {
                NcMacCheatItem *it = &g_items[g_n++];
                memset(it, 0, sizeof(*it));
                it->kind = NC_MAC_CHEAT_XCHEAT;
                snprintf(it->raw_name, sizeof(it->raw_name), "%s", x.labels[o]);
                snprintf(it->source_name, sizeof(it->source_name), "%s", x.name);
                snprintf(it->rel_file, sizeof(it->rel_file), "%s", rel);
                snprintf(it->abs_path, sizeof(it->abs_path), "%s", full);
                snprintf(it->detail, sizeof(it->detail), "%s", e->d_name);
                it->opt_idx = o;
                it->opt_total = x.nopts;
                it->core_index = -1;
                it->rank = other ? 0 : (nb > 0 ? 2 : 1);
                it->enabled = (size_t)o < strlen(st) && st[o] == '1';
                apply_names(it);
            }
        }
        nc_xcheat_free(&x);
    }
    closedir(d);
}

static int cmp_items(const void *pa, const void *pb)
{
    const NcMacCheatItem *a = pa, *b = pb;
    if (a->left != b->left) {
        return a->left ? 1 : -1;
    }
    if (a->kind != b->kind) {
        return a->kind == NC_MAC_CHEAT_TEXT ? -1 : 1;
    }
    if (a->kind == NC_MAC_CHEAT_TEXT) {
        return a->core_index - b->core_index;
    }
    /* 选项最多的 Trainer 在前（修订版 rev 略优先），同一文件内保持选项顺序 */
    const int sa = a->opt_total * 4 + (strcasestr(a->source_name, "rev") ? 1 : 0);
    const int sb = b->opt_total * 4 + (strcasestr(b->source_name, "rev") ? 1 : 0);
    if (sa != sb) {
        return sb - sa;
    }
    const int f = strcmp(a->rel_file, b->rel_file);
    return f ? f : a->opt_idx - b->opt_idx;
}

/* 筛选适配构建、排序、去重并生成可见列表 */
static void finalize(void)
{
    int best = 1;
    for (int i = g_ntext; i < g_n; i++) {
        best = g_items[i].rank > best ? g_items[i].rank : best;
    }
    for (int i = g_ntext; i < g_n; i++) {
        g_items[i].left = g_items[i].rank != best;
        g_items[i].dup = false;
    }
    qsort(g_items + g_ntext, (size_t)(g_n - g_ntext), sizeof(NcMacCheatItem), cmp_items);
    for (int i = g_ntext; i < g_n; i++) {
        if (g_items[i].left) {
            continue;
        }
        for (int j = g_ntext; j < i && !g_items[i].dup; j++) {
            if (!g_items[j].left && !g_items[j].dup) {
                g_items[i].dup = !strcasecmp(g_items[i].english_name, g_items[j].english_name) &&
                                 strcmp(g_items[i].rel_file, g_items[j].rel_file);
            }
        }
    }
    g_nvis = 0;
    for (int i = 0; i < g_n; i++) {
        NcMacCheatItem *it = &g_items[i];
        it->visible = it->display_name[0] && !((it->dup || it->left) && !it->enabled);
        if (it->visible) {
            g_vis[g_nvis++] = i;
        }
    }
}

static void scan_xcheats(void)
{
    g_n = g_ntext;
    scan_xcheat_root(g_user_cheats);
    scan_xcheat_root(g_builtin_cheats);
}

/* 启用的启动补丁的集合签名（与顺序无关），用于判断是否需要重启 */
static int cmp_str(const void *a, const void *b)
{
    return strcmp(*(char *const *)a, *(char *const *)b);
}

static void signature(char *out, size_t cap)
{
    static char tok[MAX_ITEMS][300];
    char *ptr[MAX_ITEMS];
    int n = 0;
    for (int i = 0; i < g_n; i++) {
        if (g_items[i].kind == NC_MAC_CHEAT_XCHEAT && g_items[i].enabled) {
            snprintf(tok[n], sizeof(tok[0]), "%s#%d", g_items[i].rel_file, g_items[i].opt_idx);
            ptr[n] = tok[n];
            n++;
        }
    }
    qsort(ptr, (size_t)n, sizeof(ptr[0]), cmp_str);
    out[0] = 0;
    for (int i = 0; i < n; i++) {
        if (strlen(out) + strlen(ptr[i]) + 2 < cap) {
            strcat(out, ptr[i]);
            strcat(out, ";");
        }
    }
}

/* ------------------------------------------------------------ 启动 */

/* "cheats/..." 相对路径换成绝对路径（用户目录优先）；绝对路径原样返回 */
static void resolve_path(const char *p, char *out, size_t cap)
{
    if (p[0] == '/') {
        snprintf(out, cap, "%s", p);
        return;
    }
    snprintf(out, cap, "%s/%s", g_data, p);
    if (is_file(out)) {
        return;
    }
    const char *tail = !strncmp(p, "cheats/", 7) ? p + 7 : p;
    snprintf(out, cap, "%s/%s", g_builtin_cheats, tail);
}

bool nc_mac_cheats_prepare_boot(int disc_fd, const char *const *cli_xcheats, int n_cli_xcheats,
                                const char *const *cli_cheats, int n_cli_cheats, bool cli_has_mods)
{
    g_n = g_ntext = g_nvis = 0;
    read_meta(disc_fd);
    if (!g_meta.valid) {
        g_cfg_path[0] = 0;
        return false;
    }
    snprintf(g_cfg_path, sizeof(g_cfg_path), "%s/%s.cfg", g_cfg_dir, g_meta.game_key);
    cfg_load();
    nc_log("haku-based-mac-app", "金手指: %s (%s) 构建时间 %08x", g_meta.title_name, g_meta.game_key,
           g_meta.build_time);

    /* 命令行 xcheat= 覆盖对应文件的配置 */
    for (int i = 0; i < n_cli_xcheats; i++) {
        char path[PATH_MAX + 128];
        snprintf(path, sizeof(path), "%s", cli_xcheats[i]);
        char *bar = strrchr(path, '|');
        const char *states = bar ? bar + 1 : "";
        if (bar) {
            *bar = 0;
        }
        const char *rel = strstr(path, "cheats/");
        if (rel && g_ncfgx < MAX_CFG) {
            int k = -1;
            for (int j = 0; j < g_ncfgx; j++) {
                if (!strcmp(g_cfgx[j].rel, rel)) {
                    k = j;
                }
            }
            if (k < 0) {
                k = g_ncfgx++;
                snprintf(g_cfgx[k].rel, sizeof(g_cfgx[0].rel), "%s", rel);
            }
            snprintf(g_cfgx[k].states, sizeof(g_cfgx[0].states), "%s", states);
        }
    }

    /* 文本金手指：写入核心清单（命令行已指定 mods= 时不接管清单） */
    FILE *out = NULL;
    if (!cli_has_mods) {
        mkdir_p(g_data);
        out = fopen(g_manifest, "w");
    }
    const char *dirs[4];
    char d[4][PATH_MAX];
    snprintf(d[0], sizeof(d[0]), "%s/%s/cheats.txt", g_user_mods, g_meta.game_key);
    snprintf(d[1], sizeof(d[1]), "%s/%08X/cheats.txt", g_user_mods, g_meta.title_id);
    snprintf(d[2], sizeof(d[2]), "%s/%s/cheats.txt", g_builtin_mods, g_meta.game_key);
    snprintf(d[3], sizeof(d[3]), "%s/%08X/cheats.txt", g_builtin_mods, g_meta.title_id);
    for (int i = 0; i < 4; i++) {
        dirs[i] = d[i];
    }
    for (int i = 0; i < 4; i++) {
        if (i >= 2 && !g_builtin_mods[0]) {
            break;
        }
        scan_text_file(dirs[i], out, cli_cheats, n_cli_cheats);
    }
    if (out) {
        fclose(out);
        if (g_ntext > 0) {
            nc_mods_set_manifest(g_manifest);
        } else {
            unlink(g_manifest);
        }
    }

    scan_xcheats();
    finalize();

    /* 把启用的启动补丁（按文件合并开关串）交给核心 */
    for (int i = g_ntext; i < g_n; i++) {
        const NcMacCheatItem *it = &g_items[i];
        bool first = true;
        for (int j = g_ntext; j < i; j++) {
            first &= strcmp(g_items[j].rel_file, it->rel_file) != 0;
        }
        if (!first) {
            continue;
        }
        char states[NC_XCHEAT_MAX_OPTS + 1];
        memset(states, '0', sizeof(states));
        const int total = it->opt_total < NC_XCHEAT_MAX_OPTS ? it->opt_total : NC_XCHEAT_MAX_OPTS;
        bool any = false;
        for (int j = g_ntext; j < g_n; j++) {
            if (!strcmp(g_items[j].rel_file, it->rel_file) && g_items[j].opt_idx < total) {
                states[g_items[j].opt_idx] = g_items[j].enabled ? '1' : '0';
                any |= g_items[j].enabled;
            }
        }
        states[total] = 0;
        if (any) {
            nc_xcheat_set(it->abs_path, states);
        }
    }
    /* 命令行给出的、不在扫描结果里的文件（任意路径）也交给核心 */
    for (int i = 0; i < n_cli_xcheats; i++) {
        char path[PATH_MAX + 128], full[PATH_MAX + 128];
        snprintf(path, sizeof(path), "%s", cli_xcheats[i]);
        char *bar = strrchr(path, '|');
        const char *states = bar ? bar + 1 : "";
        if (bar) {
            *bar = 0;
        }
        resolve_path(path, full, sizeof(full));
        bool known = false;
        for (int j = g_ntext; j < g_n; j++) {
            known |= !strcmp(g_items[j].abs_path, full);
        }
        if (!known) {
            nc_xcheat_set(full, states);
        }
    }
    signature(g_boot_sig, sizeof(g_boot_sig));
    nc_log("haku-based-mac-app", "金手指: 实时代码 %d 项, 启动补丁选项 %d 项, 可见 %d 项, 已启用 %d 项", g_ntext,
           g_n - g_ntext, g_nvis, nc_mac_cheats_enabled_count());
    return nc_mac_cheats_enabled_count() > 0;
}

/* ------------------------------------------------------------ 查询与操作 */

const NcMacDiscMeta *nc_mac_cheats_disc_meta(void)
{
    return &g_meta;
}

int nc_mac_cheats_item_count(void)
{
    return g_nvis;
}

const NcMacCheatItem *nc_mac_cheats_item_at(int vi)
{
    return vi >= 0 && vi < g_nvis ? &g_items[g_vis[vi]] : NULL;
}

int nc_mac_cheats_enabled_count(void)
{
    int n = 0;
    for (int i = 0; i < g_n; i++) {
        n += g_items[i].enabled;
    }
    return n;
}

bool nc_mac_cheats_needs_restart(void)
{
    char now[sizeof(g_boot_sig)];
    signature(now, sizeof(now));
    return strcmp(now, g_boot_sig) != 0;
}

bool nc_mac_cheats_toggle(int vi)
{
    if (vi < 0 || vi >= g_nvis) {
        return false;
    }
    NcMacCheatItem *it = &g_items[g_vis[vi]];
    it->enabled = !it->enabled;
    if (it->kind == NC_MAC_CHEAT_TEXT && it->core_index >= 0) {
        nc_cheat_set(it->core_index, it->enabled);      /* 下一个 vblank 起生效 */
    }
    cfg_save();
    return it->enabled;
}

void nc_mac_cheats_disable_all(void)
{
    for (int i = 0; i < g_n; i++) {
        g_items[i].enabled = false;
        if (g_items[i].kind == NC_MAC_CHEAT_TEXT && g_items[i].core_index >= 0) {
            nc_cheat_set(g_items[i].core_index, false);
        }
    }
    cfg_save();
}

/* ------------------------------------------------------------ 导入 */

static void set_msg(char *buf, size_t cap, const char *fmt, ...) __attribute__((format(printf, 3, 4)));
static void set_msg(char *buf, size_t cap, const char *fmt, ...)
{
    if (!buf || !cap) {
        return;
    }
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, cap, fmt, ap);
    va_end(ap);
}

static bool copy_file(const char *src, const char *dst)
{
    FILE *in = fopen(src, "rb");
    if (!in) {
        return false;
    }
    FILE *out = fopen(dst, "wb");
    if (!out) {
        fclose(in);
        return false;
    }
    char buf[8192];
    size_t n;
    bool ok = true;
    while ((n = fread(buf, 1, sizeof(buf), in)) > 0) {
        ok &= fwrite(buf, 1, n, out) == n;
    }
    fclose(in);
    return fclose(out) == 0 && ok;
}

bool nc_mac_cheats_import_file(const char *src, char *summary, size_t scap, char *err, size_t ecap)
{
    if (!src || !(has_ext(src, ".etm") || has_ext(src, ".xbtf"))) {
        set_msg(err, ecap, "仅支持 .etm / .xbtf 金手指文件。");
        return false;
    }
    NcXCheat x;
    if (!nc_xcheat_load(src, &x)) {
        set_msg(err, ecap, "无法解析该文件：它不是有效的 Xbox 金手指文件，或已损坏。");
        return false;
    }
    const char *base = strrchr(src, '/');
    base = base ? base + 1 : src;
    char name[256];
    size_t k = 0;
    for (const char *p = base; *p && k + 1 < sizeof(name); p++) {
        name[k++] = strchr("<>:\"/\\|?*", *p) ? ' ' : *p;
    }
    name[k] = 0;
    char ids[64] = "";
    int placed = 0;
    bool fit_now = false;
    for (int i = 0; i < 3; i++) {
        const uint32_t t = x.title_ids[i];
        if (!t) {
            continue;
        }
        bool dup = false;
        for (int j = 0; j < i; j++) {
            dup |= x.title_ids[j] == t;
        }
        if (dup) {
            continue;
        }
        char dir[PATH_MAX], dst[PATH_MAX + 300];
        snprintf(dir, sizeof(dir), "%s/%08X", g_user_cheats, t);
        snprintf(dst, sizeof(dst), "%s/%s", dir, name);
        if (mkdir_p(dir) && copy_file(src, dst)) {
            placed++;
            fit_now |= g_meta.valid && t == g_meta.title_id;
            char one[16];
            snprintf(one, sizeof(one), "%s%08X", ids[0] ? ", " : "", t);
            strncat(ids, one, sizeof(ids) - strlen(ids) - 1);
        }
    }
    const int nopts = x.nopts;
    char title[88];
    snprintf(title, sizeof(title), "%s", x.name);
    nc_xcheat_free(&x);
    if (!placed) {
        set_msg(err, ecap, "该文件没有声明适用的游戏 Title ID，或无法写入用户金手指目录。");
        return false;
    }
    if (fit_now) {
        /* 保留当前启用状态后重新扫描，让管理窗口立刻显示新金手指 */
        cfg_save();
        cfg_load();
        scan_xcheats();
        finalize();
    }
    set_msg(summary, scap, "已导入「%s」（%d 个选项），适用 Title ID：%s。%s", title, nopts, ids,
            fit_now ? "已加入当前游戏的金手指列表。" : "它不属于当前游戏，将在对应游戏中出现。");
    return true;
}
