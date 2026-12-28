#include "platform_api_vmcore.h"
#include "platform_api_extension.h"

int bh_platform_init(void) { return 0; }
void bh_platform_destroy(void) {}

void *os_malloc(unsigned size) {
    return tal_psram_malloc(size > 0 ? size : 1);
}

void *os_realloc(void *ptr, unsigned size) {
    return tal_psram_realloc(ptr, size > 0 ? size : 1);
}

void os_free(void *ptr) {
    if (ptr) tal_psram_free(ptr);
}

int os_dumps_proc_mem_info(char *out, unsigned int size) {
    (void)out; (void)size;
    return -1;
}

void *os_mmap(void *hint, size_t size, int prot, int flags, os_file_handle file) {
    (void)hint; (void)prot; (void)flags; (void)file;
    void *p = tal_psram_malloc(size > 0 ? size : 1);
    if (p) memset(p, 0, size);
    return p;
}

void os_munmap(void *addr, size_t size) {
    (void)size;
    if (addr) tal_psram_free(addr);
}

int os_mprotect(void *addr, size_t size, int prot) {
    (void)addr; (void)size; (void)prot;
    return 0;
}

void os_dcache_flush(void) {}
void os_icache_flush(void *start, size_t len) { (void)start; (void)len; }

uint64 os_time_get_boot_us(void) {
    return (uint64)tal_system_get_tick_count() * 1000ULL;
}

uint64 os_time_thread_cputime_us(void) {
    return os_time_get_boot_us();
}

int os_usleep(uint32 usec) {
    uint32 ms = (usec + 999u) / 1000u;
    if (ms == 0) ms = 1;
    tal_system_sleep(ms);
    return 0;
}

korp_tid os_self_thread(void) {
    return (korp_tid)(uintptr_t)1;
}

uint8 *os_thread_get_stack_boundary(void) {
    return NULL;
}

void os_thread_jit_write_protect_np(bool enabled) { (void)enabled; }

int os_mutex_init(korp_mutex *mutex) {
    if (!mutex) return BHT_ERROR;
    return (tal_mutex_create_init(mutex) == OPRT_OK) ? BHT_OK : BHT_ERROR;
}

int os_recursive_mutex_init(korp_mutex *mutex) {
    return os_mutex_init(mutex);
}

int os_mutex_destroy(korp_mutex *mutex) {
    if (!mutex || !*mutex) return BHT_OK;
    tal_mutex_release(*mutex);
    *mutex = NULL;
    return BHT_OK;
}

int os_mutex_lock(korp_mutex *mutex) {
    if (!mutex || !*mutex) return BHT_ERROR;
    return (tal_mutex_lock(*mutex) == OPRT_OK) ? BHT_OK : BHT_ERROR;
}

int os_mutex_unlock(korp_mutex *mutex) {
    if (!mutex || !*mutex) return BHT_ERROR;
    return (tal_mutex_unlock(*mutex) == OPRT_OK) ? BHT_OK : BHT_ERROR;
}

int os_cond_init(korp_cond *cond) {
    if (!cond) return BHT_ERROR;
    return (tal_semaphore_create_init(&cond->sem, 0, 1) == OPRT_OK) ? BHT_OK : BHT_ERROR;
}

int os_cond_destroy(korp_cond *cond) {
    if (!cond || !cond->sem) return BHT_OK;
    tal_semaphore_release(cond->sem);
    cond->sem = NULL;
    return BHT_OK;
}

int os_cond_wait(korp_cond *cond, korp_mutex *mutex) {
    if (!cond || !mutex) return BHT_ERROR;
    os_mutex_unlock(mutex);
    tal_semaphore_wait(cond->sem, SEM_WAIT_FOREVER);
    os_mutex_lock(mutex);
    return BHT_OK;
}

int os_cond_reltimedwait(korp_cond *cond, korp_mutex *mutex, uint64 useconds) {
    if (!cond || !mutex) return BHT_ERROR;
    uint32 ms = (uint32)((useconds + 999ULL) / 1000ULL);
    os_mutex_unlock(mutex);
    OPERATE_RET r = tal_semaphore_wait(cond->sem, ms);
    os_mutex_lock(mutex);
    return (r == OPRT_OK) ? BHT_OK : BHT_TIMED_OUT;
}

int os_cond_signal(korp_cond *cond) {
    if (!cond || !cond->sem) return BHT_ERROR;
    tal_semaphore_post(cond->sem);
    return BHT_OK;
}

int os_cond_broadcast(korp_cond *cond) {
    return os_cond_signal(cond);
}

int os_sem_init(korp_sem *sem, unsigned int value) {
    if (!sem) return BHT_ERROR;
    return (tal_semaphore_create_init(sem, value, 64) == OPRT_OK) ? BHT_OK : BHT_ERROR;
}

int os_sem_destroy(korp_sem *sem) {
    if (!sem || !*sem) return BHT_OK;
    tal_semaphore_release(*sem);
    *sem = NULL;
    return BHT_OK;
}

int os_sem_wait(korp_sem *sem) {
    if (!sem || !*sem) return BHT_ERROR;
    return (tal_semaphore_wait(*sem, SEM_WAIT_FOREVER) == OPRT_OK) ? BHT_OK : BHT_ERROR;
}

int os_sem_reltimedwait(korp_sem *sem, uint64 useconds) {
    if (!sem || !*sem) return BHT_ERROR;
    uint32 ms = (uint32)((useconds + 999ULL) / 1000ULL);
    return (tal_semaphore_wait(*sem, ms) == OPRT_OK) ? BHT_OK : BHT_TIMED_OUT;
}

int os_sem_post(korp_sem *sem) {
    if (!sem || !*sem) return BHT_ERROR;
    return (tal_semaphore_post(*sem) == OPRT_OK) ? BHT_OK : BHT_ERROR;
}

int os_getpagesize(void) { return 4096; }

void *os_mremap(void *old_addr, size_t old_size, size_t new_size) {
    (void)old_size;
    return tal_psram_realloc(old_addr, new_size > 0 ? new_size : 1);
}
