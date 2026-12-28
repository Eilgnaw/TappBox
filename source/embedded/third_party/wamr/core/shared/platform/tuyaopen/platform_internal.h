#ifndef _PLATFORM_INTERNAL_H
#define _PLATFORM_INTERNAL_H

#include "tal_api.h"
#include "tal_memory.h"
#include "tal_mutex.h"
#include "tal_semaphore.h"
#include "tal_thread.h"
#include "tal_system.h"

#include <inttypes.h>
#include <stdbool.h>
#include <stdarg.h>
#include <ctype.h>
#include <limits.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

#ifndef BH_PLATFORM_TUYAOPEN
#define BH_PLATFORM_TUYAOPEN
#endif

#define BH_APPLET_PRESERVED_STACK_SIZE (2 * BH_KB)
#define BH_THREAD_DEFAULT_PRIORITY 5

typedef THREAD_HANDLE korp_thread;
typedef THREAD_HANDLE korp_tid;
typedef MUTEX_HANDLE  korp_mutex;
typedef SEM_HANDLE    korp_sem;

typedef struct {
    int dummy;
} korp_rwlock;

typedef struct korp_cond {
    SEM_HANDLE sem;
} korp_cond;

#define os_printf  printf
#define os_vprintf vprintf

typedef int os_file_handle;
typedef void *os_dir_stream;
typedef int os_raw_file_handle;

static inline os_file_handle os_get_invalid_handle(void) { return -1; }

#define os_malloc  wamr_os_malloc
#define os_realloc wamr_os_realloc
#define os_free    wamr_os_free
void *os_mremap(void *old_addr, size_t old_size, size_t new_size);
int os_getpagesize(void);
#endif /* _PLATFORM_INTERNAL_H */
