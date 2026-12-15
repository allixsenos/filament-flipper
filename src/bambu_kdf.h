#pragma once

#include <stddef.h>
#include <stdint.h>

#define BAMBU_SECTORS 16
#define BAMBU_KEY_SIZE 6

// Derive the per-tag MIFARE Classic keys from the 4-byte UID.
// HKDF-SHA256, salt = Bambu master key, info = "RFID-A\0" / "RFID-B\0",
// 96 bytes of output split into 16 six-byte keys. Same as repair.py in
// queengooborg/Bambu-Lab-RFID-Library.
void bambu_kdf_derive(
    const uint8_t* uid,
    size_t uid_len,
    uint8_t keys_a[BAMBU_SECTORS][BAMBU_KEY_SIZE],
    uint8_t keys_b[BAMBU_SECTORS][BAMBU_KEY_SIZE]);
