#include "bridge.h"

#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

static char g_res_app_dir[512] = {0};

void sys_res_init(const char *app_dir) {
    if (app_dir && app_dir[0]) {
        snprintf(g_res_app_dir, sizeof(g_res_app_dir), "%s", app_dir);
    } else {
        g_res_app_dir[0] = '\0';
    }
}

void sys_res_cleanup(void) {
    g_res_app_dir[0] = '\0';
}

bool sys_res_resolve_path(const char *rel_path, bool allow_icon, char *out_full, size_t out_len) {
    if (!g_res_app_dir[0] || !rel_path || !rel_path[0] || !out_full) return false;
    if (rel_path[0] == '/' || rel_path[0] == '\\') return false;
    if (strstr(rel_path, "..") != NULL || strchr(rel_path, '\\') != NULL) return false;

    /* Accept "assets/foo.png" or bare "foo.png" (auto-prefixed to assets/) */
    if (strncmp(rel_path, "assets/", 7) == 0) {
        snprintf(out_full, out_len, "%s/%s", g_res_app_dir, rel_path);
        return true;
    }
    if (allow_icon && strcmp(rel_path, "icon.png") == 0) {
        snprintf(out_full, out_len, "%s/icon.png", g_res_app_dir);
        return true;
    }
    snprintf(out_full, out_len, "%s/assets/%s", g_res_app_dir, rel_path);
    return true;
}

/* Native: size(rel_path) -> file size in bytes (or -1) */
static int32_t native_res_size(wasm_exec_env_t env, const char *rel_path) {
    (void)env;
    char full[640];
    if (!sys_res_resolve_path(rel_path, false, full, sizeof(full))) return -1;

    struct stat st;
    if (stat(full, &st) != 0 || !S_ISREG(st.st_mode)) return -1;
    return (int32_t)st.st_size;
}

/* Native: read(rel_path, offset, out_buf, max_len) -> bytes read (or -1) */
static int32_t native_res_read(wasm_exec_env_t env, const char *rel_path,
                               int32_t offset, void *out_buf, uint32_t max_len) {
    (void)env;
    if (!out_buf || max_len == 0 || offset < 0) return -1;

    char full[640];
    if (!sys_res_resolve_path(rel_path, false, full, sizeof(full))) return -1;

    FILE *fp = fopen(full, "rb");
    if (!fp) return -1;
    if (offset > 0 && fseek(fp, (long)offset, SEEK_SET) != 0) {
        fclose(fp);
        return -1;
    }

    size_t n = fread(out_buf, 1, max_len, fp);
    fclose(fp);
    return (int32_t)n;
}

static NativeSymbol g_sys_res_natives[] = {
    { "size", (void *)native_res_size, "($)i",   NULL },
    { "read", (void *)native_res_read, "($i*~)i", NULL },
};

NativeSymbol *sys_res_get_natives(uint32_t *count) {
    *count = (uint32_t)(sizeof(g_sys_res_natives) / sizeof(g_sys_res_natives[0]));
    return g_sys_res_natives;
}
