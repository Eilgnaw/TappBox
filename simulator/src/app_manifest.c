#include "app_manifest.h"
#include "cJSON.h"

#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

static void copy_json_str(cJSON *root, const char *key, char *dst, size_t dst_len, const char *def) {
    cJSON *item = cJSON_GetObjectItemCaseSensitive(root, key);
    const char *src = (cJSON_IsString(item) && item->valuestring) ? item->valuestring : def;
    if (!src) src = "";
    snprintf(dst, dst_len, "%s", src);
}

static int32_t get_json_int(cJSON *root, const char *key, int32_t def) {
    cJSON *item = cJSON_GetObjectItemCaseSensitive(root, key);
    if (cJSON_IsNumber(item)) {
        return (int32_t)item->valueint;
    }
    return def;
}

bool tapp_manifest_parse_buf(const char *json_str, const char *app_dir, tapp_manifest_t *out) {
    if (!json_str || !out) return false;
    memset(out, 0, sizeof(*out));

    cJSON *root = cJSON_Parse(json_str);
    if (!root) return false;

    copy_json_str(root, "id", out->id, sizeof(out->id), "");
    copy_json_str(root, "name", out->name, sizeof(out->name), out->id);
    copy_json_str(root, "version", out->version, sizeof(out->version), "1.0.0");
    copy_json_str(root, "icon", out->icon, sizeof(out->icon), "icon.png");
    copy_json_str(root, "entry", out->entry, sizeof(out->entry), "app.wasm");
    copy_json_str(root, "runtime", out->runtime, sizeof(out->runtime), "wasm");

    out->memory_pages    = get_json_int(root, "memoryPages", 2);
    out->stack_size_kb   = get_json_int(root, "stackSizeKB", 16);
    out->tick_ms         = get_json_int(root, "tickMs", 0);
    out->min_api_version = get_json_int(root, "minApiVersion", 1);

    out->permissions = 0;
    cJSON *perms = cJSON_GetObjectItemCaseSensitive(root, "permissions");
    if (cJSON_IsArray(perms)) {
        cJSON *p = NULL;
        cJSON_ArrayForEach(p, perms) {
            if (!cJSON_IsString(p) || !p->valuestring) continue;
            if (strcmp(p->valuestring, "net") == 0)        out->permissions |= TAPP_PERM_NET;
            else if (strcmp(p->valuestring, "tcp") == 0)   out->permissions |= TAPP_PERM_TCP;
            else if (strcmp(p->valuestring, "httpd") == 0) out->permissions |= TAPP_PERM_HTTPD;
            else if (strcmp(p->valuestring, "mqtt") == 0)  out->permissions |= TAPP_PERM_MQTT;
            else if (strcmp(p->valuestring, "audio") == 0)  out->permissions |= TAPP_PERM_AUDIO;
            else if (strcmp(p->valuestring, "mic") == 0)    out->permissions |= TAPP_PERM_MIC;
            else if (strcmp(p->valuestring, "asr") == 0)    out->permissions |= TAPP_PERM_ASR;
            else if (strcmp(p->valuestring, "system") == 0) out->permissions |= TAPP_PERM_SYSTEM;
            else if (strcmp(p->valuestring, "appmgr") == 0) out->permissions |= TAPP_PERM_APPMGR;
            else if (strcmp(p->valuestring, "lan") == 0)    out->permissions |= TAPP_PERM_LAN;
            else if (strcmp(p->valuestring, "tts") == 0)    out->permissions |= TAPP_PERM_TTS;
            else if (strcmp(p->valuestring, "ai") == 0)     out->permissions |= TAPP_PERM_AI;
        }
    }

    if (app_dir) {
        snprintf(out->dir_path, sizeof(out->dir_path), "%s", app_dir);
    }

    cJSON_Delete(root);

    if (out->id[0] == '\0' || strcmp(out->runtime, "wasm") != 0) {
        return false;
    }
    if (out->memory_pages < 1) out->memory_pages = 1;
    if (out->memory_pages > 64) out->memory_pages = 64;
    if (out->stack_size_kb < 4) out->stack_size_kb = 4;
    if (out->stack_size_kb > 256) out->stack_size_kb = 256;

    return true;
}

bool tapp_manifest_parse_file(const char *json_path, const char *app_dir, tapp_manifest_t *out) {
    FILE *fp = fopen(json_path, "rb");
    if (!fp) return false;

    fseek(fp, 0, SEEK_END);
    long sz = ftell(fp);
    fseek(fp, 0, SEEK_SET);
    if (sz <= 0 || sz > 64 * 1024) {
        fclose(fp);
        return false;
    }

    char *buf = (char *)malloc((size_t)sz + 1);
    if (!buf) {
        fclose(fp);
        return false;
    }
    size_t n = fread(buf, 1, (size_t)sz, fp);
    fclose(fp);
    buf[n] = '\0';

    bool ok = tapp_manifest_parse_buf(buf, app_dir, out);
    free(buf);
    return ok;
}

static int cmp_manifest_by_id(const void *a, const void *b) {
    const tapp_manifest_t *ma = (const tapp_manifest_t *)a;
    const tapp_manifest_t *mb = (const tapp_manifest_t *)b;
    return strcmp(ma->id, mb->id);
}

int tapp_manifest_scan_dir(const char *apps_dir, tapp_manifest_t *out_list, int max_count) {
    if (!apps_dir || !out_list || max_count <= 0) return 0;

    DIR *dir = opendir(apps_dir);
    if (!dir) return 0;

    int count = 0;
    struct dirent *ent;
    while ((ent = readdir(dir)) != NULL && count < max_count) {
        if (ent->d_name[0] == '.') continue;

        char app_dir[512];
        snprintf(app_dir, sizeof(app_dir), "%s/%s", apps_dir, ent->d_name);

        struct stat st;
        if (stat(app_dir, &st) != 0 || !S_ISDIR(st.st_mode)) continue;

        char manifest_path[600];
        snprintf(manifest_path, sizeof(manifest_path), "%s/manifest.json", app_dir);

        if (tapp_manifest_parse_file(manifest_path, app_dir, &out_list[count])) {
            count++;
        }
    }
    closedir(dir);

    if (count > 1) {
        qsort(out_list, (size_t)count, sizeof(tapp_manifest_t), cmp_manifest_by_id);
    }
    return count;
}
