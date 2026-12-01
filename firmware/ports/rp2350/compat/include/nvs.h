/**
 * RP2350 compat: nvs.h, over the power-cut-safe store (store/kvstore.c) on a
 * reserved flash region (compat/include/leek_flash_layout.h).
 *
 * Semantics follow ESP-IDF's NVS where the firmware relies on them: every
 * set/erase is durable and atomic when it returns, in call order, and
 * nvs_commit() groups nothing; a READONLY open of a namespace nobody created
 * answers ESP_ERR_NVS_NOT_FOUND (a READWRITE open creates it); a get of the
 * wrong type answers NOT_FOUND; a blob buffer too short answers
 * ESP_ERR_NVS_INVALID_LENGTH and sets the length needed; keys and namespaces
 * are at most 15 characters; a set with the bytes already stored writes
 * nothing. One difference, in the safe direction: an overwritten or erased
 * value is zeroed on the chip, not just marked deleted.
 */
#ifndef LEEK_COMPAT_NVS_H
#define LEEK_COMPAT_NVS_H

#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"

typedef uint32_t nvs_handle_t;
typedef nvs_handle_t nvs_handle;

typedef enum {
    NVS_READONLY,
    NVS_READWRITE,
} nvs_open_mode_t;
typedef nvs_open_mode_t nvs_open_mode;

#define NVS_KEY_NAME_MAX_SIZE 16

esp_err_t nvs_open(const char *ns, nvs_open_mode_t mode, nvs_handle_t *out);
void      nvs_close(nvs_handle_t handle);
esp_err_t nvs_commit(nvs_handle_t handle);
esp_err_t nvs_set_u8(nvs_handle_t h, const char *key, uint8_t value);
esp_err_t nvs_get_u8(nvs_handle_t h, const char *key, uint8_t *out);
esp_err_t nvs_set_blob(nvs_handle_t h, const char *key, const void *v, size_t len);
esp_err_t nvs_get_blob(nvs_handle_t h, const char *key, void *out, size_t *len);
esp_err_t nvs_erase_key(nvs_handle_t handle, const char *key);
esp_err_t nvs_erase_all(nvs_handle_t handle);

#endif
