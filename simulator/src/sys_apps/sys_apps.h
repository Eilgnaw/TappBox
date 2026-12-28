#ifndef TAPP_SYS_APPS_H
#define TAPP_SYS_APPS_H

#include <stdbool.h>

/* Built-in firmware System Apps (updated with firmware, never uninstalled) */
void sys_app_settings_open(void);
void sys_app_store_open(void);

bool sys_app_is_active(void);
void sys_app_close_active(void);

#endif /* TAPP_SYS_APPS_H */
