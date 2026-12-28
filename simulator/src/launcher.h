#ifndef TAPP_LAUNCHER_H
#define TAPP_LAUNCHER_H

#include "app_manifest.h"

void launcher_init(const char *apps_dir);
void launcher_show(const char *status_banner);
void launcher_refresh(void);
void launcher_lock(bool animate);
void launcher_unlock(bool animate);
bool launcher_is_locked(void);
bool launcher_launch_by_id(const char *app_id);
void launcher_set_honeycomb_mode(bool enable);
bool launcher_get_honeycomb_mode(void);

#endif /* TAPP_LAUNCHER_H */
