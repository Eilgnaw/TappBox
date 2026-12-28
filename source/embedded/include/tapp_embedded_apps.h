#ifndef TAPP_EMBEDDED_APPS_H
#define TAPP_EMBEDDED_APPS_H

#include <stdint.h>

typedef struct {
    const char    *rel_path;
    const uint8_t *data;
    uint32_t       size;
} tapp_embedded_asset_t;

typedef struct {
    const char                  *id;
    const char                  *name;
    const char                  *version;
    int32_t                      memory_pages;
    int32_t                      stack_size_kb;
    int32_t                      tick_ms;
    const uint8_t               *wasm_data;
    uint32_t                     wasm_size;
    const tapp_embedded_asset_t *assets;
    uint32_t                     asset_count;
    const char                  *sd_dir; /* non-NULL for SD card installed apps */
} tapp_builtin_app_t;

#define TAPP_BUILTIN_APP_COUNT 14
extern const tapp_builtin_app_t g_builtin_apps[TAPP_BUILTIN_APP_COUNT];

#endif /* TAPP_EMBEDDED_APPS_H */
