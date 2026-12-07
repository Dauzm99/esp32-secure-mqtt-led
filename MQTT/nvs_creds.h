#pragma once

#include <Arduino.h>
#include <Preferences.h>
#include <esp_system.h>
#include <mbedtls/aes.h>

struct Credentials {
  String wifiSsid;
  String wifiPass;
  String mqttHost;
  String mqttUser;
  String mqttPass;
};

namespace NvsCreds {

constexpr const char* NVS_NAMESPACE = "creds";

// Derives a 16-byte AES-128 key bound to this specific ESP32's hardware eFuse MAC
inline void deriveDeviceKey(uint8_t key[16]) {
  const uint8_t salt[16] = {
    0x4C, 0x45, 0x44, 0x5F, 0x4D, 0x51, 0x54, 0x54,
    0x5F, 0x4E, 0x56, 0x53, 0x5F, 0x56, 0x32, 0x21
  };
  uint64_t mac = ESP.getEfuseMac();
  for (int i = 0; i < 16; i++) {
    key[i] = salt[i] ^ (uint8_t)((mac >> ((i % 8) * 8)) & 0xFF);
  }
}

// AES-128-CTR encrypt/decrypt helper (CTR mode is symmetric)
inline void aesCtrCrypt(const uint8_t iv[16], const uint8_t* in, uint8_t* out, size_t len) {
  uint8_t key[16];
  uint8_t nonce[16];
  uint8_t streamBlock[16] = {0};
  size_t ncOff = 0;

  deriveDeviceKey(key);
  memcpy(nonce, iv, 16);

  mbedtls_aes_context ctx;
  mbedtls_aes_init(&ctx);
  mbedtls_aes_setkey_enc(&ctx, key, 128);
  mbedtls_aes_crypt_ctr(&ctx, len, &ncOff, nonce, streamBlock, in, out);
  mbedtls_aes_free(&ctx);
}

// Encrypts a string with a fresh random 16-byte IV and stores [IV | ciphertext] in NVS
inline void putEncrypted(Preferences& prefs, const char* keyName, const String& value) {
  if (value.length() == 0) {
    prefs.remove(keyName);
    return;
  }

  size_t len = value.length();
  uint8_t* buf = new uint8_t[16 + len];

  // Fill 16-byte IV using ESP32 hardware TRNG
  for (int i = 0; i < 16; i += 4) {
    uint32_t r = esp_random();
    memcpy(buf + i, &r, 4);
  }

  aesCtrCrypt(buf, reinterpret_cast<const uint8_t*>(value.c_str()), buf + 16, len);
  prefs.putBytes(keyName, buf, 16 + len);
  delete[] buf;
}

// Reads [IV | ciphertext] from NVS and decrypts back into a String
inline String getDecrypted(Preferences& prefs, const char* keyName) {
  size_t totalLen = prefs.getBytesLength(keyName);
  if (totalLen <= 16) {
    return "";
  }

  size_t dataLen = totalLen - 16;
  uint8_t* buf = new uint8_t[totalLen];
  uint8_t* plain = new uint8_t[dataLen + 1];

  prefs.getBytes(keyName, buf, totalLen);
  aesCtrCrypt(buf, buf + 16, plain, dataLen);
  plain[dataLen] = '\0';

  String result(reinterpret_cast<char*>(plain));
  delete[] buf;
  delete[] plain;
  return result;
}

inline bool load(Credentials& creds) {
  Preferences prefs;
  if (!prefs.begin(NVS_NAMESPACE, true)) {
    return false;
  }
  creds.wifiSsid = getDecrypted(prefs, "ssid");
  creds.wifiPass = getDecrypted(prefs, "pass");
  creds.mqttHost = getDecrypted(prefs, "mhost");
  creds.mqttUser = getDecrypted(prefs, "muser");
  creds.mqttPass = getDecrypted(prefs, "mpass");
  prefs.end();
  return creds.wifiSsid.length() > 0 && creds.mqttHost.length() > 0;
}

inline void save(const Credentials& creds) {
  Preferences prefs;
  prefs.begin(NVS_NAMESPACE, false);
  putEncrypted(prefs, "ssid", creds.wifiSsid);
  putEncrypted(prefs, "pass", creds.wifiPass);
  putEncrypted(prefs, "mhost", creds.mqttHost);
  putEncrypted(prefs, "muser", creds.mqttUser);
  putEncrypted(prefs, "mpass", creds.mqttPass);
  prefs.end();
}

inline void clear() {
  Preferences prefs;
  prefs.begin(NVS_NAMESPACE, false);
  prefs.clear();
  prefs.end();
}

}  // namespace NvsCreds
