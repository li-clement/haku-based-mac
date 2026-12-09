/*
 * haku-based-mac native core — logging to stderr and the Android log.
 */
#include "native/core/nc.h"

#include <pthread.h>
#include <stdio.h>
#include <unistd.h>

#ifdef __ANDROID__
#include <android/log.h>
#endif

static FILE *g_log_fp;
static pthread_mutex_t g_log_mu = PTHREAD_MUTEX_INITIALIZER;

void nc_log_open_file(const char *path)
{
    if (!path || !path[0]) {
        return;
    }
    FILE *fp = fopen(path, "w");
    if (!fp) {
        return;
    }
    setvbuf(fp, NULL, _IOLBF, 0);
    if (!isatty(STDERR_FILENO)) {
        /* 桌面双击启动无可见终端：重定向 stderr 到日志文件以一并捕获 MoltenVK 底层日志 */
        if (dup2(fileno(fp), STDERR_FILENO) >= 0) {
            setvbuf(stderr, NULL, _IOLBF, 0);
        }
        fclose(fp);
        return;
    }
    pthread_mutex_lock(&g_log_mu);
    if (g_log_fp) {
        fclose(g_log_fp);
    }
    g_log_fp = fp;
    pthread_mutex_unlock(&g_log_mu);
}

void nc_log(const char *tag, const char *fmt, ...)
{
    char buf[1024];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    fprintf(stderr, "%s: %s\n", tag, buf);
    if (g_log_fp) {
        pthread_mutex_lock(&g_log_mu);
        if (g_log_fp) {
            fprintf(g_log_fp, "%s: %s\n", tag, buf);
            fflush(g_log_fp);
        }
        pthread_mutex_unlock(&g_log_mu);
    }
#ifdef __ANDROID__
    __android_log_write(ANDROID_LOG_INFO, tag, buf);
#endif
}

void nc_dump_line(int fd, const char *line, size_t len)
{
    if (fd >= 0) {
        write(fd, line, len);
        return;
    }
    char tag[64] = "haku-based-mac-native";
    const char *colon = memchr(line, ':', len);
    if (colon && (size_t)(colon - line) < sizeof(tag)) {
        memcpy(tag, line, (size_t)(colon - line));
        tag[colon - line] = '\0';
        len -= (size_t)(colon - line) + 1;
        line = colon + 1;
    }
    while (len && *line == ' ') {
        line++;
        len--;
    }
    while (len && line[len - 1] == '\n') {
        len--;
    }
    nc_log(tag, "%.*s", (int)len, line);
}
