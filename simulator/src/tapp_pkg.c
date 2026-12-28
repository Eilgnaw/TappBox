#include "tapp_pkg.h"
#include "app_manifest.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

uint32_t tapp_crc32(const uint8_t *data, size_t len) {
    uint32_t crc = 0xFFFFFFFFu;
    for (size_t i = 0; i < len; i++) {
        crc ^= data[i];
        for (int b = 0; b < 8; b++) {
            uint32_t mask = -(crc & 1u);
            crc = (crc >> 1) ^ (0xEDB88320u & mask);
        }
    }
    return ~crc;
}

static bool is_safe_app_id(const char *id) {
    if (!id || id[0] == '\0') return false;
    if (strstr(id, "..") != NULL) return false;
    if (strchr(id, '/') != NULL || strchr(id, '\\') != NULL) return false;
    return true;
}

static bool is_safe_entry_path(const char *path) {
    if (!path || path[0] == '\0') return false;
    if (path[0] == '/' || path[0] == '\\') return false;
    if (strstr(path, "..") != NULL) return false;
    if (strchr(path, '\\') != NULL) return false;
    /* Protect user save data from being overwritten by a package */
    if (strcmp(path, "data.json") == 0) return false;

    /* Allow root files without slash, or relative paths under assets/ (max 2 slashes) */
    const char *slash = strchr(path, '/');
    if (!slash) return true;

    if (strncmp(path, "assets/", 7) != 0) return false;
    int depth = 0;
    for (const char *p = path; *p; p++) {
        if (*p == '/') {
            depth++;
            if (p[1] == '/' || p[1] == '\0') return false;
        }
    }
    return depth <= 3;
}

static bool ensure_dir(const char *path) {
    if (mkdir(path, 0755) == 0) return true;
    if (errno == EEXIST) return true;
    return false;
}

static bool ensure_parent_dirs(const char *base_dir, const char *rel_path) {
    char tmp[640];
    snprintf(tmp, sizeof(tmp), "%s/%s", base_dir, rel_path);
    char *last_slash = strrchr(tmp, '/');
    if (!last_slash) return true;
    *last_slash = '\0';

    size_t base_len = strlen(base_dir);
    for (char *p = tmp + base_len + 1; *p; p++) {
        if (*p == '/') {
            *p = '\0';
            if (!ensure_dir(tmp)) return false;
            *p = '/';
        }
    }
    return ensure_dir(tmp);
}

bool tapp_pkg_install(const char *tapp_path,
                      const char *apps_dir,
                      char *out_app_id,
                      size_t id_size,
                      char *err_buf,
                      size_t err_size) {
    FILE *fp = fopen(tapp_path, "rb");
    if (!fp) {
        snprintf(err_buf, err_size, "Cannot open %s", tapp_path);
        return false;
    }

    fseek(fp, 0, SEEK_END);
    long file_sz = ftell(fp);
    fseek(fp, 0, SEEK_SET);

    if (file_sz < (long)sizeof(tapp_pkg_header_t) || file_sz > 8 * 1024 * 1024) {
        fclose(fp);
        snprintf(err_buf, err_size, "Invalid .tapp file size (%ld bytes)", file_sz);
        return false;
    }

    uint8_t *buf = (uint8_t *)malloc((size_t)file_sz);
    if (!buf) {
        fclose(fp);
        snprintf(err_buf, err_size, "Out of memory reading .tapp");
        return false;
    }
    if (fread(buf, 1, (size_t)file_sz, fp) != (size_t)file_sz) {
        free(buf);
        fclose(fp);
        snprintf(err_buf, err_size, "Short read on %s", tapp_path);
        return false;
    }
    fclose(fp);

    const tapp_pkg_header_t *hdr = (const tapp_pkg_header_t *)buf;
    if (memcmp(hdr->magic, TAPP_MAGIC, 4) != 0) {
        free(buf);
        snprintf(err_buf, err_size, "Bad magic (expected TAPP)");
        return false;
    }
    if (hdr->version != TAPP_PKG_VERSION) {
        free(buf);
        snprintf(err_buf, err_size, "Unsupported .tapp version %u (expected %u)",
                 hdr->version, TAPP_PKG_VERSION);
        return false;
    }
    if ((hdr->flags & TAPP_FLAG_WASM) == 0) {
        free(buf);
        snprintf(err_buf, err_size, "Package is not marked as WAMR/wasm runtime");
        return false;
    }
    if (hdr->file_count == 0 || hdr->file_count > 128) {
        free(buf);
        snprintf(err_buf, err_size, "Invalid file_count %u", hdr->file_count);
        return false;
    }

    uint32_t calc_crc = tapp_crc32(buf + sizeof(tapp_pkg_header_t),
                                   (size_t)file_sz - sizeof(tapp_pkg_header_t));
    if (calc_crc != hdr->crc32) {
        free(buf);
        snprintf(err_buf, err_size, "CRC32 mismatch (got 0x%08X, expected 0x%08X)",
                 calc_crc, hdr->crc32);
        return false;
    }

    size_t table_end = sizeof(tapp_pkg_header_t) +
                       (size_t)hdr->file_count * sizeof(tapp_pkg_entry_t);
    if (table_end > (size_t)file_sz) {
        free(buf);
        snprintf(err_buf, err_size, "Truncated index table");
        return false;
    }

    const tapp_pkg_entry_t *entries =
        (const tapp_pkg_entry_t *)(buf + sizeof(tapp_pkg_header_t));

    /* Step 1: validate all entry paths and locate manifest.json */
    const tapp_pkg_entry_t *manifest_ent = NULL;
    for (uint16_t i = 0; i < hdr->file_count; i++) {
        char name_buf[65];
        memcpy(name_buf, entries[i].name, 64);
        name_buf[64] = '\0';

        if (!is_safe_entry_path(name_buf)) {
            free(buf);
            snprintf(err_buf, err_size, "Unsafe path in package: %s", name_buf);
            return false;
        }
        if ((size_t)entries[i].offset + (size_t)entries[i].size > (size_t)file_sz ||
            entries[i].offset < table_end) {
            free(buf);
            snprintf(err_buf, err_size, "Entry out of bounds: %s", name_buf);
            return false;
        }
        if (strcmp(name_buf, "manifest.json") == 0) {
            manifest_ent = &entries[i];
        }
    }

    if (!manifest_ent) {
        free(buf);
        snprintf(err_buf, err_size, "Package missing manifest.json");
        return false;
    }

    char *manifest_str = (char *)malloc(manifest_ent->size + 1);
    if (!manifest_str) {
        free(buf);
        snprintf(err_buf, err_size, "Out of memory");
        return false;
    }
    memcpy(manifest_str, buf + manifest_ent->offset, manifest_ent->size);
    manifest_str[manifest_ent->size] = '\0';

    tapp_manifest_t manifest;
    bool ok = tapp_manifest_parse_buf(manifest_str, "", &manifest);
    free(manifest_str);
    if (!ok || !is_safe_app_id(manifest.id)) {
        free(buf);
        snprintf(err_buf, err_size, "Invalid manifest.json or app id");
        return false;
    }

    /* Step 2: unpack files (preserving existing data.json on upgrade) */
    if (!ensure_dir(apps_dir)) {
        free(buf);
        snprintf(err_buf, err_size, "Cannot create apps dir: %s", apps_dir);
        return false;
    }

    char dest_dir[512];
    snprintf(dest_dir, sizeof(dest_dir), "%s/%s", apps_dir, manifest.id);
    if (!ensure_dir(dest_dir)) {
        free(buf);
        snprintf(err_buf, err_size, "Cannot create app dir: %s", dest_dir);
        return false;
    }

    for (uint16_t i = 0; i < hdr->file_count; i++) {
        char name_buf[65];
        memcpy(name_buf, entries[i].name, 64);
        name_buf[64] = '\0';

        if (!ensure_parent_dirs(dest_dir, name_buf)) {
            free(buf);
            snprintf(err_buf, err_size, "Cannot create parent dir for %s", name_buf);
            return false;
        }

        char out_path[640];
        snprintf(out_path, sizeof(out_path), "%s/%s", dest_dir, name_buf);

        FILE *out_fp = fopen(out_path, "wb");
        if (!out_fp) {
            free(buf);
            snprintf(err_buf, err_size, "Cannot write %s", out_path);
            return false;
        }
        if (entries[i].size > 0 &&
            fwrite(buf + entries[i].offset, 1, entries[i].size, out_fp) != entries[i].size) {
            fclose(out_fp);
            free(buf);
            snprintf(err_buf, err_size, "Write failed on %s", out_path);
            return false;
        }
        fclose(out_fp);
    }

    if (out_app_id && id_size > 0) {
        snprintf(out_app_id, id_size, "%s", manifest.id);
    }
    free(buf);
    return true;
}
