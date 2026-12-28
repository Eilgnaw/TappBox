#ifndef TAPP_PKG_H
#define TAPP_PKG_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define TAPP_MAGIC "TAPP"
#define TAPP_PKG_VERSION 2
#define TAPP_FLAG_WASM 0x0001

typedef struct __attribute__((packed)) {
    char     magic[4];   /* "TAPP" */
    uint16_t version;    /* 2 (supports assets/ relative subpaths) */
    uint16_t flags;      /* bit 0 = 1 => runtime=wasm */
    uint16_t file_count; /* number of entries in index table */
    uint16_t reserved;
    uint32_t crc32;      /* IEEE CRC32 of everything after this 16-byte header */
} tapp_pkg_header_t;

typedef struct __attribute__((packed)) {
    char     name[64];   /* null-terminated relative path (e.g. "assets/bg.png") */
    uint32_t offset;     /* byte offset from start of .tapp file */
    uint32_t size;       /* byte length of file */
} tapp_pkg_entry_t;

uint32_t tapp_crc32(const uint8_t *data, size_t len);

bool tapp_pkg_install(const char *tapp_path,
                      const char *apps_dir,
                      char *out_app_id,
                      size_t id_size,
                      char *err_buf,
                      size_t err_size);

#endif /* TAPP_PKG_H */
