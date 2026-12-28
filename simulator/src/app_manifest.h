#ifndef TAPP_MANIFEST_H
#define TAPP_MANIFEST_H

#include <stdbool.h>
#include <stdint.h>

#define TAPP_PERM_NET   (1u << 0)
#define TAPP_PERM_TCP   (1u << 1)
#define TAPP_PERM_HTTPD (1u << 2)
#define TAPP_PERM_MQTT  (1u << 3)
#define TAPP_PERM_AUDIO  (1u << 4)
#define TAPP_PERM_MIC    (1u << 5)
#define TAPP_PERM_ASR    (1u << 6)
#define TAPP_PERM_SYSTEM (1u << 7)
#define TAPP_PERM_APPMGR (1u << 8)
#define TAPP_PERM_LAN    (1u << 9)
#define TAPP_PERM_TTS    (1u << 10)
#define TAPP_PERM_AI     (1u << 11)

typedef struct {
    char id[64];
    char name[64];
    char version[32];
    char icon[64];
    char entry[64];
    char runtime[16];
    int32_t memory_pages;
    int32_t stack_size_kb;
    int32_t tick_ms;
    int32_t min_api_version;
    uint32_t permissions;
    char dir_path[512];
} tapp_manifest_t;

bool tapp_manifest_parse_buf(const char *json_str, const char *app_dir, tapp_manifest_t *out);
bool tapp_manifest_parse_file(const char *json_path, const char *app_dir, tapp_manifest_t *out);
int  tapp_manifest_scan_dir(const char *apps_dir, tapp_manifest_t *out_list, int max_count);

#endif /* TAPP_MANIFEST_H */
