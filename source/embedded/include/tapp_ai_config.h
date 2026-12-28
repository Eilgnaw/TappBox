#ifndef TAPP_AI_CONFIG_H
#define TAPP_AI_CONFIG_H

/* TuyaOpen IoT / AI credentials.
 *
 * For local builds, copy `tapp_ai_config.local.h.example` to
 * `tapp_ai_config.local.h` (gitignored) and fill in your PID / UUID / AUTHKEY,
 * or configure them via TuyaOpenIDE / tal_kv keys:
 *   "tb_tuya_pid", "tb_tuya_uuid", "tb_tuya_authkey"
 */
#if defined(__has_include)
#if __has_include("tapp_ai_config.local.h")
#include "tapp_ai_config.local.h"
#endif
#endif

#ifndef TAPP_TUYA_PRODUCT_ID
#define TAPP_TUYA_PRODUCT_ID ""
#endif

#ifndef TAPP_TUYA_UUID
#define TAPP_TUYA_UUID ""
#endif

/* Note: Tuya AUTHKEY is strictly 32 chars (AUTHKEY_LENGTH == 32 in tuya_authorize.c). */
#ifndef TAPP_TUYA_AUTHKEY
#define TAPP_TUYA_AUTHKEY ""
#endif

#endif /* TAPP_AI_CONFIG_H */
