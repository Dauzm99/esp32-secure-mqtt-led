#pragma once

#include <Arduino.h>
#include <Preferences.h>
#include <esp_system.h>
#include <mbedtls/aes.h>
#include <string.h>

struct Credentials {
  String wifiSsid;
  String wifiPass;
  String mqttHost;
  String mqttUser;
  String mqttPass;
};

namespace NvsCreds {

constexpr const char* NVS_NAMESPACE = "creds";

// Validates that a credential string contains only printable ASCII characters
inline bool isPrintableAscii(const String& value) {
  for (size_t i = 0; i < value.length(); i++) {
    uint8_t c = static_cast<uint8_t>(value[i]);
    if (c < 0x20 || c > 0x7E) {
      return false;
    }
  }
  return true;
}

// Derives a 16-byte AES-128 key bound to this specific ESP32's hardware eFuse MAC
inline void deriveDeviceKey(uint8_t key[16]) {
  const uint8_t salt[16] = {
    0x4C, 0x45, 0x44, 0x5F, 0x4D, 0x51, 0x54, 0x54,
    0x5F, 0x4E, 0x56, 0x53, 0x5F, 0x56, 0x32, 0x21
  };
  uint64_t mac = ESP.getEfuseMac();
  for (int i = 0; i < 16; i++) {
    key[i] = salt[i] ^ static_cast<uint8_t>((mac >> ((i % 8) * 8)) & 0xFF);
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
inline bool putEncrypted(Preferences& prefs, const char* keyName, const String& value) {
  if (value.length() == 0) {
    if (prefs.isKey(keyName)) {
      prefs.remove(keyName);
    }
    return true;
  }

  size_t len = value.length();
  uint8_t* buf = new uint8_t[16 + len];

  // Fill 16-byte IV using ESP32 hardware RNG
  for (int i = 0; i < 16; i += 4) {
    uint32_t r = esp_random();
    memcpy(buf + i, &r, 4);
  }

  aesCtrCrypt(buf, reinterpret_cast<const uint8_t*>(value.c_str()), buf + 16, len);
  size_t written = prefs.putBytes(keyName, buf, 16 + len);
  delete[] buf;
  return written == (16 + len);
}

// Reads [IV | ciphertext] from NVS and decrypts back into a String
inline String getDecrypted(Preferences& prefs, const char* keyName) {
  if (!prefs.isKey(keyName)) {
    return "";
  }

  size_t totalLen = prefs.getBytesLength(keyName);
  if (totalLen <= 16) {
    return "";
  }

  size_t dataLen = totalLen - 16;
  uint8_t* buf = new uint8_t[totalLen];
  uint8_t* plain = new uint8_t[dataLen + 1];

  size_t readLen = prefs.getBytes(keyName, buf, totalLen);
  String result;
  if (readLen == totalLen) {
    aesCtrCrypt(buf, buf + 16, plain, dataLen);
    if (memchr(plain, '\0', dataLen) == nullptr) {
      plain[dataLen] = '\0';
      result = String(reinterpret_cast<char*>(plain));
    }
  }

  delete[] buf;
  delete[] plain;
  return result;
}

inline bool load(Credentials& creds) {
  Preferences prefs;
  // Open read-write so first-boot creation does not emit NVS NOT_FOUND error logs
  if (!prefs.begin(NVS_NAMESPACE, false)) {
    return false;
  }
  creds.wifiSsid = getDecrypted(prefs, "ssid");
  creds.wifiPass = getDecrypted(prefs, "pass");
  creds.mqttHost = getDecrypted(prefs, "mhost");
  creds.mqttUser = getDecrypted(prefs, "muser");
  creds.mqttPass = getDecrypted(prefs, "mpass");
  prefs.end();

  bool valid = creds.wifiSsid.length() > 0 &&
               creds.mqttHost.length() > 0 &&
               creds.mqttUser.length() > 0 &&
               creds.mqttPass.length() > 0 &&
               isPrintableAscii(creds.wifiSsid) &&
               isPrintableAscii(creds.wifiPass) &&
               isPrintableAscii(creds.mqttHost) &&
               isPrintableAscii(creds.mqttUser) &&
               isPrintableAscii(creds.mqttPass);
  return valid;
}

inline bool save(const Credentials& creds) {
  Preferences prefs;
  if (!prefs.begin(NVS_NAMESPACE, false)) {
    return false;
  }
  bool ok = putEncrypted(prefs, "ssid", creds.wifiSsid) &&
            putEncrypted(prefs, "pass", creds.wifiPass) &&
            putEncrypted(prefs, "mhost", creds.mqttHost) &&
            putEncrypted(prefs, "muser", creds.mqttUser) &&
            putEncrypted(prefs, "mpass", creds.mqttPass);
  prefs.end();
  return ok;
}

inline void clear() {
  Preferences prefs;
  if (prefs.begin(NVS_NAMESPACE, false)) {
    prefs.clear();
    prefs.end();
  }
}

}  // namespace NvsCreds
