#include "tray_scanner.h"

#include <furi_hal.h>
#include <nfc/protocols/iso14443_3a/iso14443_3a_poller_sync.h>
#include <nfc/protocols/mf_classic/mf_classic_poller_sync.h>

#include "bambu_kdf.h"

#define TRAY_UID_BLOCK 9
#define POLL_INTERVAL_MS 100
#define KEY_INTERVAL_MS 15
#define REMOVAL_POLLS 3

static bool read_tray_uid(Nfc* nfc, const Iso14443_3aData* tag, MfClassicBlock* block) {
    size_t uid_len;
    const uint8_t* uid = iso14443_3a_get_uid(tag, &uid_len);
    if(uid_len != 4 || iso14443_3a_get_sak(tag) != 0x08) return false;

    uint8_t keys_a[BAMBU_SECTORS][BAMBU_KEY_SIZE];
    uint8_t keys_b[BAMBU_SECTORS][BAMBU_KEY_SIZE];
    bambu_kdf_derive(uid, uid_len, keys_a, keys_b);
    MfClassicKey key;
    memcpy(key.data, keys_a[TRAY_UID_BLOCK / 4], sizeof(key.data));
    return mf_classic_poller_sync_read_block(nfc, TRAY_UID_BLOCK, &key, MfClassicKeyTypeA, block) ==
           MfClassicErrorNone;
}

static bool type_tray_uid(const MfClassicBlock* block) {
    static const char hex[] = "0123456789ABCDEF";
    for(size_t i = 0; i < sizeof(block->data); i++) {
        char digits[] = {hex[block->data[i] >> 4], hex[block->data[i] & 0x0F]};
        for(size_t j = 0; j < sizeof(digits); j++) {
            uint16_t key = HID_ASCII_TO_KEY(digits[j]);
            if(digits[j] >= 'A' && (furi_hal_hid_get_led_state() & HID_KB_LED_CAPS)) {
                key &= ~KEY_MOD_LEFT_SHIFT;
            }
            if(!furi_hal_hid_is_connected() || !furi_hal_hid_kb_press(key)) return false;
            furi_delay_ms(KEY_INTERVAL_MS);
            if(!furi_hal_hid_kb_release(key)) return false;
            furi_delay_ms(KEY_INTERVAL_MS);
        }
    }
    return true;
}

void tray_scanner_run(
    Nfc* nfc,
    volatile bool* cancel,
    NotificationApp* notifications,
    void (*status)(const char* text, void* context),
    void* context) {
    Iso14443_3aData* tag = iso14443_3a_alloc();
    bool wait_removal = false;
    uint8_t missing = 0;
    const char* message = "Connect\nUSB cable";
    const char* shown = NULL;

    while(!*cancel) {
        if(wait_removal) {
            if(iso14443_3a_poller_sync_read(nfc, tag) == Iso14443_3aErrorNone) {
                missing = 0;
            } else if(++missing >= REMOVAL_POLLS) {
                wait_removal = false;
                missing = 0;
            }
        } else if(!furi_hal_hid_is_connected()) {
            message = "Connect\nUSB cable";
        } else {
            message = "Hold the\nspool tag\nto scan";
            if(iso14443_3a_poller_sync_read(nfc, tag) == Iso14443_3aErrorNone && !*cancel) {
                MfClassicBlock block;
                bool read = read_tray_uid(nfc, tag, &block);
                if(*cancel) break;
                bool sent = read && type_tray_uid(&block);
                furi_hal_hid_kb_release_all();
                notification_message(notifications, sent ? &sequence_success : &sequence_error);
                message = sent ? "Sent!\nRemove tag" :
                                 (read ? "USB failed\nRemove tag" : "Read failed\nRemove tag");
                wait_removal = true;
            }
        }

        if(message != shown) {
            status(message, context);
            shown = message;
        }
        furi_delay_ms(POLL_INTERVAL_MS);
    }

    iso14443_3a_free(tag);
}
