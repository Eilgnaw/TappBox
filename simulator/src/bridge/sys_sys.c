#include "bridge.h"
#include "wasm_container.h"
#include "cJSON.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static char g_storage_path[640] = {0};

void sys_sys_init(const char *app_dir) {
    if (app_dir && app_dir[0]) {
        snprintf(g_storage_path, sizeof(g_storage_path), "%s/data.json", app_dir);
    } else {
        g_storage_path[0] = '\0';
    }
}

void sys_sys_cleanup(void) {
    g_storage_path[0] = '\0';
}

static cJSON *load_storage_json(void) {
    if (!g_storage_path[0]) return cJSON_CreateObject();
    FILE *fp = fopen(g_storage_path, "rb");
    if (!fp) return cJSON_CreateObject();

    fseek(fp, 0, SEEK_END);
    long sz = ftell(fp);
    fseek(fp, 0, SEEK_SET);
    if (sz <= 0 || sz > 256 * 1024) {
        fclose(fp);
        return cJSON_CreateObject();
    }

    char *buf = (char *)malloc((size_t)sz + 1);
    if (!buf) {
        fclose(fp);
        return cJSON_CreateObject();
    }
    size_t n = fread(buf, 1, (size_t)sz, fp);
    fclose(fp);
    buf[n] = '\0';

    cJSON *root = cJSON_Parse(buf);
    free(buf);
    if (!root || !cJSON_IsObject(root)) {
        if (root) cJSON_Delete(root);
        return cJSON_CreateObject();
    }
    return root;
}

static bool save_storage_json(cJSON *root) {
    if (!g_storage_path[0] || !root) return false;
    char *printed = cJSON_Print(root);
    if (!printed) return false;

    FILE *fp = fopen(g_storage_path, "wb");
    if (!fp) {
        free(printed);
        return false;
    }
    size_t len = strlen(printed);
    bool ok = (fwrite(printed, 1, len, fp) == len);
    fclose(fp);
    free(printed);
    return ok;
}

/* Native: exit() */
static void native_exit(wasm_exec_env_t env) {
    (void)env;
    wasm_container_request_exit(NULL);
}

/* Native: get_time_ms() -> int32 */
static int32_t native_get_time_ms(wasm_exec_env_t env) {
    (void)env;
    return (int32_t)lv_tick_get();
}

/* Native: get_touch(out_xy, byte_len) -> pressed (0/1) */
static int32_t native_get_touch(wasm_exec_env_t env, void *out_xy, uint32_t byte_len) {
    (void)env;
    int32_t x = 0, y = 0, pressed = 0;
    wasm_container_get_touch_state(&x, &y, &pressed);
    if (out_xy && byte_len >= 8) {
        int32_t *coords = (int32_t *)out_xy;
        coords[0] = x;
        coords[1] = y;
    }
    return pressed;
}

/* Native: storage_get(key, out_buf, len) -> bytes written (or -1 if not found) */
static int32_t native_storage_get(wasm_exec_env_t env, const char *key,
                                  void *out_buf, uint32_t buf_len) {
    (void)env;
    if (!key || !out_buf || buf_len == 0) return -1;

    cJSON *root = load_storage_json();
    cJSON *item = cJSON_GetObjectItemCaseSensitive(root, key);
    if (!cJSON_IsString(item) || !item->valuestring) {
        cJSON_Delete(root);
        return -1;
    }

    size_t len = strlen(item->valuestring);
    if (len >= buf_len) len = buf_len - 1;
    memcpy(out_buf, item->valuestring, len);
    ((char *)out_buf)[len] = '\0';

    cJSON_Delete(root);
    return (int32_t)len;
}

/* Native: storage_set(key, val) -> 0 on success, -1 on error */
static int32_t native_storage_set(wasm_exec_env_t env, const char *key, const char *val) {
    (void)env;
    if (!key || !val) return -1;

    cJSON *root = load_storage_json();
    if (cJSON_HasObjectItem(root, key)) {
        cJSON_ReplaceItemInObjectCaseSensitive(root, key, cJSON_CreateString(val));
    } else {
        cJSON_AddStringToObject(root, key, val);
    }

    bool ok = save_storage_json(root);
    cJSON_Delete(root);
    return ok ? 0 : -1;
}

static NativeSymbol g_sys_sys_natives[] = {
    { "exit",        (void *)native_exit,        "()",     NULL },
    { "get_time_ms", (void *)native_get_time_ms, "()i",    NULL },
    { "get_touch",   (void *)native_get_touch,   "(*~)i",  NULL },
    { "storage_get", (void *)native_storage_get, "($*~)i", NULL },
    { "storage_set", (void *)native_storage_set, "($$)i",  NULL },
};

NativeSymbol *sys_sys_get_natives(uint32_t *count) {
    *count = (uint32_t)(sizeof(g_sys_sys_natives) / sizeof(g_sys_sys_natives[0]));
    return g_sys_sys_natives;
}
