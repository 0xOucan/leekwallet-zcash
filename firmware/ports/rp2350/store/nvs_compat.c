/**
 * ESP-IDF's nvs_* API over kvstore. See compat/include/nvs.h for the
 * semantics kept, and kvstore.h for why they hold across a power cut.
 *
 * Portable: the platform supplies the flash and the lock (nvs_port.h), so the
 * host suite runs this file unchanged.
 */

#include "nvs.h"
#include "nvs_flash.h"
#include "nvs_port.h"
#include "kvstore.h"

#include <stdbool.h>
#include <string.h>

#define MAX_HANDLES 16

static kv_store store;
static bool     mounted;
static uint32_t mount_gen = 1;

static struct {
    bool     used;
    bool     readonly;
    uint32_t gen;
    char     ns[KV_NAME_MAX + 1];
} handles[MAX_HANDLES];

kv_store *leek_nvs_store(void) { return mounted ? &store : NULL; }

static esp_err_t map_err(kv_err e)
{
    switch (e) {
        case KV_OK:          return ESP_OK;
        case KV_NOT_FOUND:   return ESP_ERR_NVS_NOT_FOUND;
        case KV_NO_SPACE:    return ESP_ERR_NVS_NOT_ENOUGH_SPACE;
        case KV_TOO_LONG:    return ESP_ERR_NVS_VALUE_TOO_LONG;
        case KV_BAD_NAME:    return ESP_ERR_NVS_INVALID_NAME;
        case KV_NOT_MOUNTED: return ESP_ERR_NVS_NOT_INITIALIZED;
        case KV_INVALID:     return ESP_ERR_INVALID_ARG;
        case KV_IO:
        default:             return ESP_FAIL;
    }
}

static esp_err_t check_name(const char *s)
{
    if (!s || !*s) return ESP_ERR_NVS_INVALID_NAME;
    if (strnlen(s, KV_NAME_MAX + 1) > KV_NAME_MAX) return ESP_ERR_NVS_KEY_TOO_LONG;
    return ESP_OK;
}

/* Handle value: generation in the high bits, slot+1 in the low byte, so a
 * handle kept across nvs_flash_deinit() is refused rather than reused. */
static int slot_of(nvs_handle_t h)
{
    uint32_t i = (h & 0xFFu);
    if (i == 0 || i > MAX_HANDLES) return -1;
    i--;
    if (!handles[i].used || handles[i].gen != (h >> 8) || !mounted) return -1;
    return (int)i;
}

/* ------------------------------------------------------------ partition */

esp_err_t nvs_flash_init(void)
{
    leek_nvs_port_lock();
    esp_err_t rc = ESP_OK;
    if (!mounted) {
        const kv_flash *fl = leek_nvs_port_flash();
        kv_err e = fl ? kv_mount(&store, fl) : KV_INVALID;
        if (e == KV_OK) {
            mounted = true;
        } else {
            rc = (e == KV_INVALID) ? ESP_ERR_NVS_PART_NOT_FOUND : map_err(e);
        }
    }
    leek_nvs_port_unlock();
    return rc;
}

esp_err_t nvs_flash_deinit(void)
{
    leek_nvs_port_lock();
    esp_err_t rc = ESP_ERR_NVS_NOT_INITIALIZED;
    if (mounted) {
        kv_unmount(&store);
        mounted = false;
        memset(handles, 0, sizeof handles);
        mount_gen++;
        rc = ESP_OK;
    }
    leek_nvs_port_unlock();
    return rc;
}

esp_err_t nvs_flash_erase(void)
{
    leek_nvs_port_lock();
    if (mounted) {
        kv_unmount(&store);
        mounted = false;
        memset(handles, 0, sizeof handles);
        mount_gen++;
    }
    esp_err_t rc = ESP_OK;
    const kv_flash *fl = leek_nvs_port_flash();
    if (!fl || fl->size % KV_SECTOR_SIZE) {
        rc = ESP_ERR_NVS_PART_NOT_FOUND;
    } else {
        /* Left unmounted, as ESP-IDF leaves it: the caller inits again. */
        for (uint32_t off = 0; off < fl->size && rc == ESP_OK; off += KV_SECTOR_SIZE) {
            if (fl->erase(fl->ctx, off) != 0) rc = ESP_FAIL;
        }
    }
    leek_nvs_port_unlock();
    return rc;
}

/* -------------------------------------------------------------- handles */

esp_err_t nvs_open(const char *ns, nvs_open_mode_t mode, nvs_handle_t *out)
{
    if (!out) return ESP_ERR_INVALID_ARG;
    esp_err_t rc = check_name(ns);
    if (rc != ESP_OK) return rc;

    leek_nvs_port_lock();
    if (!mounted) {
        rc = ESP_ERR_NVS_NOT_INITIALIZED;
    } else if (mode == NVS_READONLY) {
        if (!kv_ns_exists(&store, ns)) rc = ESP_ERR_NVS_NOT_FOUND;
    } else {
        rc = map_err(kv_ns_create(&store, ns));
    }
    if (rc == ESP_OK) {
        int slot = -1;
        for (int i = 0; i < MAX_HANDLES; i++) {
            if (!handles[i].used) { slot = i; break; }
        }
        if (slot < 0) {
            rc = ESP_ERR_NVS_NOT_ENOUGH_SPACE;   /* what IDF says when out of handles */
        } else {
            handles[slot].used = true;
            handles[slot].readonly = (mode == NVS_READONLY);
            handles[slot].gen = mount_gen;
            memset(handles[slot].ns, 0, sizeof handles[slot].ns);
            memcpy(handles[slot].ns, ns, strlen(ns));
            *out = (mount_gen << 8) | (uint32_t)(slot + 1);
        }
    }
    leek_nvs_port_unlock();
    return rc;
}

void nvs_close(nvs_handle_t h)
{
    leek_nvs_port_lock();
    int i = slot_of(h);
    if (i >= 0) memset(&handles[i], 0, sizeof handles[i]);
    leek_nvs_port_unlock();
}

esp_err_t nvs_commit(nvs_handle_t h)
{
    /* Every set is already on the chip; there is nothing to group. */
    leek_nvs_port_lock();
    esp_err_t rc = slot_of(h) >= 0 ? ESP_OK : ESP_ERR_NVS_INVALID_HANDLE;
    leek_nvs_port_unlock();
    return rc;
}

/* ---------------------------------------------------------------- values */

static esp_err_t set_typed(nvs_handle_t h, const char *key, uint8_t type,
                           const void *v, size_t len)
{
    esp_err_t rc = check_name(key);
    if (rc != ESP_OK) return rc;
    if (len > KV_MAX_VALUE) return ESP_ERR_NVS_VALUE_TOO_LONG;
    if (len && !v) return ESP_ERR_INVALID_ARG;
    leek_nvs_port_lock();
    int i = slot_of(h);
    if (i < 0) rc = ESP_ERR_NVS_INVALID_HANDLE;
    else if (handles[i].readonly) rc = ESP_ERR_NVS_READ_ONLY;
    else rc = map_err(kv_set(&store, handles[i].ns, key, type, v, len));
    leek_nvs_port_unlock();
    return rc;
}

esp_err_t nvs_set_u8(nvs_handle_t h, const char *key, uint8_t value)
{
    return set_typed(h, key, KV_T_U8, &value, 1);
}

esp_err_t nvs_set_blob(nvs_handle_t h, const char *key, const void *v, size_t len)
{
    return set_typed(h, key, KV_T_BLOB, v, len);
}

/* A value of the other type is NOT_FOUND, as in ESP-IDF, where items are
 * looked up by type. */
static esp_err_t get_typed(nvs_handle_t h, const char *key, uint8_t want,
                           void *out, size_t *len)
{
    esp_err_t rc = check_name(key);
    if (rc != ESP_OK) return rc;
    if (!len) return ESP_ERR_INVALID_ARG;
    leek_nvs_port_lock();
    int i = slot_of(h);
    if (i < 0) {
        rc = ESP_ERR_NVS_INVALID_HANDLE;
    } else {
        uint8_t type = 0;
        size_t stored = 0;
        kv_err e = kv_get(&store, handles[i].ns, key, &type, NULL, &stored);
        if (e != KV_OK) {
            rc = map_err(e);
        } else if (type != want) {
            rc = ESP_ERR_NVS_NOT_FOUND;
        } else if (!out) {
            *len = stored;
        } else if (*len < stored) {
            *len = stored;
            rc = ESP_ERR_NVS_INVALID_LENGTH;
        } else {
            size_t n = *len;
            rc = map_err(kv_get(&store, handles[i].ns, key, NULL, out, &n));
            if (rc == ESP_OK) *len = n;
        }
    }
    leek_nvs_port_unlock();
    return rc;
}

esp_err_t nvs_get_u8(nvs_handle_t h, const char *key, uint8_t *out)
{
    if (!out) return ESP_ERR_INVALID_ARG;
    size_t len = 1;
    return get_typed(h, key, KV_T_U8, out, &len);
}

esp_err_t nvs_get_blob(nvs_handle_t h, const char *key, void *out, size_t *len)
{
    return get_typed(h, key, KV_T_BLOB, out, len);
}

esp_err_t nvs_erase_key(nvs_handle_t h, const char *key)
{
    esp_err_t rc = check_name(key);
    if (rc != ESP_OK) return rc;
    leek_nvs_port_lock();
    int i = slot_of(h);
    if (i < 0) rc = ESP_ERR_NVS_INVALID_HANDLE;
    else if (handles[i].readonly) rc = ESP_ERR_NVS_READ_ONLY;
    else rc = map_err(kv_erase_key(&store, handles[i].ns, key));
    leek_nvs_port_unlock();
    return rc;
}

esp_err_t nvs_erase_all(nvs_handle_t h)
{
    leek_nvs_port_lock();
    esp_err_t rc;
    int i = slot_of(h);
    if (i < 0) rc = ESP_ERR_NVS_INVALID_HANDLE;
    else if (handles[i].readonly) rc = ESP_ERR_NVS_READ_ONLY;
    else rc = map_err(kv_erase_ns(&store, handles[i].ns));
    leek_nvs_port_unlock();
    return rc;
}
