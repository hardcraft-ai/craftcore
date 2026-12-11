// Minimal mbed TLS: AES-CTR and SHA-256 for encrypting the stored Wi-Fi settings.
#pragma once

#define MBEDTLS_AES_C
#define MBEDTLS_CIPHER_MODE_CTR
#define MBEDTLS_SHA256_C
#define MBEDTLS_AES_ROM_TABLES
#define MBEDTLS_AES_FEWER_TABLES
// The browser console's WebSocket handshake (web.c): SHA-1 of the key, in base64
#define MBEDTLS_SHA1_C
#define MBEDTLS_BASE64_C
