#pragma once

#include <furi.h>
#include <nfc/nfc.h>
#include <nfc/protocols/mf_classic/mf_classic.h>

typedef enum {
    SpoolReadOk,
    SpoolReadCancelled,
    SpoolReadNotMfClassic, // a tag answered, but it is not a MIFARE Classic 1K
    SpoolReadKeysRejected, // MIFARE Classic, but the Bambu keys do not open it
} SpoolReadResult;

// Blocks until a Bambu tag is read, the tag is rejected, or *cancel turns true.
// On SpoolReadOk, data holds the full dump with the derived keys filled into
// every sector trailer, so it can be saved as a complete .nfc file.
// status, if not NULL, is called from this thread with short progress texts.
SpoolReadResult spool_reader_read(
    Nfc* nfc,
    MfClassicData* data,
    volatile bool* cancel,
    void (*status)(const char* text, void* context),
    void* context);
