#include "nvs_creds.h"

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "esp_mac.h"
#include "esp_random.h"
#include "nvs.h"
#include "nvs_flash.h"
#include "psa/crypto.h"

#define NVS_NAMESPACE "creds"

bool nvs_creds_is_printable_ascii(const char *value)
{
    if (value == NULL) {
        return false;
    }
    for (size_t i = 0; value[i] != '\0'; i++) {
        uint8_t c = (uint8_t)value[i];
        if (c < 0x20U || c > 0x7EU) {
            return false;
        }
    }
    return true;
}

// Derives the exact same 16-byte hardware eFuse-MAC-bound AES-128 key as v2/v3/v4
static void derive_device_key(uint8_t key[16])
{
    static const uint8_t salt[16] = {
        0x4C, 0x45, 0x44, 0x5F, 0x4D, 0x51, 0x54, 0x54,
        0x5F, 0x4E, 0x56, 0x53, 0x5F, 0x56, 0x32, 0x21
    };
    uint64_t mac = 0;
    esp_efuse_mac_get_default((uint8_t *)&mac);
    for (int i = 0; i < 16; i++) {
        key[i] = salt[i] ^ (uint8_t)((mac >> ((i % 8) * 8)) & 0xFFU);
    }
}

// Symmetric AES-128-CTR encrypt/decrypt via ESP-IDF v6 TF-PSA-Crypto
static bool aes_ctr_crypt(const uint8_t iv[16], const uint8_t *in, uint8_t *out, size_t len)
{
    if (len == 0) {
        return true;
    }

    uint8_t raw_key[16];
    derive_device_key(raw_key);

    psa_key_attributes_t attr = PSA_KEY_ATTRIBUTES_INIT;
    psa_set_key_type(&attr, PSA_KEY_TYPE_AES);
    psa_set_key_bits(&attr, 128);
    psa_set_key_algorithm(&attr, PSA_ALG_CTR);
    psa_set_key_usage_flags(&attr, PSA_KEY_USAGE_ENCRYPT | PSA_KEY_USAGE_DECRYPT);

    psa_key_id_t key_id = 0;
    psa_status_t st = psa_import_key(&attr, raw_key, sizeof(raw_key), &key_id);
    memset(raw_key, 0, sizeof(raw_key));
    if (st != PSA_SUCCESS) {
        return false;
    }

    psa_cipher_operation_t op = PSA_CIPHER_OPERATION_INIT;
    bool ok = false;
    size_t out_len = 0;
    size_t finish_len = 0;

    if (psa_cipher_encrypt_setup(&op, key_id, PSA_ALG_CTR) == PSA_SUCCESS &&
        psa_cipher_set_iv(&op, iv, 16) == PSA_SUCCESS &&
        psa_cipher_update(&op, in, len, out, len, &out_len) == PSA_SUCCESS &&
        psa_cipher_finish(&op, out + out_len, len - out_len, &finish_len) == PSA_SUCCESS &&
        (out_len + finish_len) == len) {
        ok = true;
    } else {
        psa_cipher_abort(&op);
    }

    psa_destroy_key(key_id);
    return ok;
}

static bool put_encrypted(nvs_handle_t handle, const char *key_name, const char *value)
{
    size_t len = strlen(value);
    if (len == 0) {
        esp_err_t err = nvs_erase_key(handle, key_name);
        return (err == ESP_OK || err == ESP_ERR_NVS_NOT_FOUND);
    }

    uint8_t *buf = (uint8_t *)malloc(16 + len);
    if (buf == NULL) {
        return false;
    }

    esp_fill_random(buf, 16);
    bool ok = aes_ctr_crypt(buf, (const uint8_t *)value, buf + 16, len);
    if (ok) {
        ok = (nvs_set_blob(handle, key_name, buf, 16 + len) == ESP_OK);
    }
    free(buf);
    return ok;
}

static bool get_decrypted(nvs_handle_t handle, const char *key_name, char *out, size_t out_size)
{
    out[0] = '\0';

    size_t blob_len = 0;
    esp_err_t err = nvs_get_blob(handle, key_name, NULL, &blob_len);
    if (err == ESP_ERR_NVS_NOT_FOUND) {
        return true;  // Missing optional key (e.g., open Wi-Fi password)
    }
    if (err != ESP_OK || blob_len <= 16U || (blob_len - 16U) >= out_size) {
        return false;
    }

    uint8_t *buf = (uint8_t *)malloc(blob_len);
    if (buf == NULL) {
        return false;
    }

    size_t data_len = blob_len - 16U;
    bool ok = false;
    if (nvs_get_blob(handle, key_name, buf, &blob_len) == ESP_OK &&
        aes_ctr_crypt(buf, buf + 16, (uint8_t *)out, data_len)) {
        out[data_len] = '\0';
        ok = (memchr(out, '\0', data_len) == NULL) && nvs_creds_is_printable_ascii(out);
        if (!ok) {
            out[0] = '\0';
        }
    }

    free(buf);
    return ok;
}

bool nvs_creds_load(nvs_credentials_t *out_creds)
{
    if (out_creds == NULL) {
        return false;
    }
    memset(out_creds, 0, sizeof(*out_creds));

    nvs_handle_t handle;
    if (nvs_open(NVS_NAMESPACE, NVS_READWRITE, &handle) != ESP_OK) {
        return false;
    }

    bool ok_ssid = get_decrypted(handle, "ssid", out_creds->wifi_ssid, sizeof(out_creds->wifi_ssid));
    bool ok_pass = get_decrypted(handle, "pass", out_creds->wifi_pass, sizeof(out_creds->wifi_pass));
    bool ok_host = get_decrypted(handle, "mhost", out_creds->mqtt_host, sizeof(out_creds->mqtt_host));
    nvs_close(handle);

    return ok_ssid && ok_pass && ok_host &&
           out_creds->wifi_ssid[0] != '\0' &&
           out_creds->mqtt_host[0] != '\0';
}

bool nvs_creds_save(const nvs_credentials_t *creds)
{
    if (creds == NULL) {
        return false;
    }

    nvs_handle_t handle;
    if (nvs_open(NVS_NAMESPACE, NVS_READWRITE, &handle) != ESP_OK) {
        return false;
    }

    bool ok = true;
    ok = put_encrypted(handle, "ssid", creds->wifi_ssid) && ok;
    ok = put_encrypted(handle, "pass", creds->wifi_pass) && ok;
    ok = put_encrypted(handle, "mhost", creds->mqtt_host) && ok;

    // Scrub legacy v2/v2.1 MQTT password keys if present
    (void)nvs_erase_key(handle, "muser");
    (void)nvs_erase_key(handle, "mpass");

    if (ok) {
        ok = (nvs_commit(handle) == ESP_OK);
    }
    nvs_close(handle);
    return ok;
}

void nvs_creds_clear(void)
{
    nvs_handle_t handle;
    if (nvs_open(NVS_NAMESPACE, NVS_READWRITE, &handle) == ESP_OK) {
        nvs_erase_all(handle);
        nvs_commit(handle);
        nvs_close(handle);
    }
}
