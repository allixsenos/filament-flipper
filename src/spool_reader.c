#include "spool_reader.h"

#include <bit_lib/bit_lib.h>
#include <nfc/nfc_poller.h>
#include <nfc/protocols/iso14443_3a/iso14443_3a.h>
#include <nfc/protocols/iso14443_3a/iso14443_3a_poller.h>
#include <nfc/protocols/mf_classic/mf_classic_poller.h>

#include "bambu_kdf.h"

#define TAG "SpoolReader"

#define FLAG_DONE (1UL << 0)
#define POLL_SLICE_MS 100
#define READ_TIMEOUT_MS 4000

// ---- Step 1: wait for any ISO14443-3A tag and get its UID ----

typedef struct {
    FuriThreadId thread;
    volatile bool ready;
} DetectContext;

static NfcCommand detect_callback(NfcGenericEvent event, void* context) {
    DetectContext* ctx = context;
    const Iso14443_3aPollerEvent* e = event.event_data;
    if(e->type == Iso14443_3aPollerEventTypeReady) {
        ctx->ready = true;
        furi_thread_flags_set(ctx->thread, FLAG_DONE);
        return NfcCommandStop;
    }
    // No tag yet, or a failed activation: keep polling.
    return NfcCommandContinue;
}

// Returns true with uid/sak filled when a tag is present, false on cancel.
static bool wait_for_tag(Nfc* nfc, Iso14443_3aData* out, volatile bool* cancel) {
    DetectContext ctx = {.thread = furi_thread_get_current_id(), .ready = false};
    furi_thread_flags_clear(FLAG_DONE);

    NfcPoller* poller = nfc_poller_alloc(nfc, NfcProtocolIso14443_3a);
    nfc_poller_start(poller, detect_callback, &ctx);
    while(!ctx.ready && !*cancel) {
        furi_thread_flags_wait(FLAG_DONE, FuriFlagWaitAny, POLL_SLICE_MS);
    }
    nfc_poller_stop(poller);
    if(ctx.ready) {
        iso14443_3a_copy(out, nfc_poller_get_data(poller));
    }
    nfc_poller_free(poller);
    furi_thread_flags_clear(FLAG_DONE);
    return ctx.ready;
}

// ---- Step 2: read every sector with the keys derived from the UID ----

typedef struct {
    FuriThreadId thread;
    uint8_t keys_a[BAMBU_SECTORS][BAMBU_KEY_SIZE];
    uint8_t next_sector;
    volatile bool done;
    volatile bool success;
} ReadContext;

static NfcCommand read_callback(NfcGenericEvent event, void* context) {
    ReadContext* ctx = context;
    MfClassicPollerEvent* e = event.event_data;
    NfcCommand command = NfcCommandContinue;

    switch(e->type) {
    case MfClassicPollerEventTypeRequestMode:
        e->data->poller_mode.mode = MfClassicPollerModeRead;
        break;
    case MfClassicPollerEventTypeRequestReadSector: {
        MfClassicPollerEventDataReadSectorRequest* req = &e->data->read_sector_request_data;
        if(ctx->next_sector < BAMBU_SECTORS) {
            req->sector_num = ctx->next_sector;
            memcpy(req->key.data, ctx->keys_a[ctx->next_sector], BAMBU_KEY_SIZE);
            req->key_type = MfClassicKeyTypeA;
            req->key_provided = true;
            ctx->next_sector++;
        } else {
            req->key_provided = false;
        }
        break;
    }
    case MfClassicPollerEventTypeSuccess:
        ctx->success = true;
        command = NfcCommandStop;
        break;
    case MfClassicPollerEventTypeFail:
    case MfClassicPollerEventTypeCardLost:
        command = NfcCommandStop;
        break;
    default:
        break;
    }

    if(command == NfcCommandStop) {
        ctx->done = true;
        furi_thread_flags_set(ctx->thread, FLAG_DONE);
    }
    return command;
}

static bool read_sectors(
    Nfc* nfc,
    const uint8_t keys_a[BAMBU_SECTORS][BAMBU_KEY_SIZE],
    MfClassicData* data,
    volatile bool* cancel) {
    ReadContext* ctx = malloc(sizeof(ReadContext));
    memset(ctx, 0, sizeof(ReadContext));
    ctx->thread = furi_thread_get_current_id();
    memcpy(ctx->keys_a, keys_a, sizeof(ctx->keys_a));
    furi_thread_flags_clear(FLAG_DONE);

    NfcPoller* poller = nfc_poller_alloc(nfc, NfcProtocolMfClassic);
    nfc_poller_start(poller, read_callback, ctx);
    uint32_t waited = 0;
    while(!ctx->done && !*cancel && waited < READ_TIMEOUT_MS) {
        furi_thread_flags_wait(FLAG_DONE, FuriFlagWaitAny, POLL_SLICE_MS);
        waited += POLL_SLICE_MS;
    }
    nfc_poller_stop(poller);

    bool ok = ctx->success;
    if(!ok) {
        // A partial read still counts if every block the parser needs arrived.
        const MfClassicData* got = nfc_poller_get_data(poller);
        uint8_t sectors = 0, keys = 0;
        mf_classic_get_read_sectors_and_keys(got, &sectors, &keys);
        ok = sectors >= 5; // sectors 0-4 hold blocks 0-19, everything the parser reads
    }
    if(ok) {
        mf_classic_copy(data, nfc_poller_get_data(poller));
    }
    nfc_poller_free(poller);
    furi_thread_flags_clear(FLAG_DONE);
    free(ctx);
    return ok;
}

SpoolReadResult spool_reader_read(
    Nfc* nfc,
    MfClassicData* data,
    volatile bool* cancel,
    void (*status)(const char* text, void* context),
    void* context) {
    Iso14443_3aData* tag = iso14443_3a_alloc();
    uint8_t (*keys_a)[BAMBU_KEY_SIZE] = malloc(BAMBU_SECTORS * BAMBU_KEY_SIZE);
    uint8_t (*keys_b)[BAMBU_KEY_SIZE] = malloc(BAMBU_SECTORS * BAMBU_KEY_SIZE);
    SpoolReadResult result = SpoolReadCancelled;
    uint8_t failures = 0;

    while(!*cancel) {
        if(status) status("Hold the\nspool tag to\nthe back of\nthe Flipper", context);
        if(!wait_for_tag(nfc, tag, cancel)) break;

        size_t uid_len = 0;
        const uint8_t* uid = iso14443_3a_get_uid(tag, &uid_len);
        uint8_t sak = iso14443_3a_get_sak(tag);
        FURI_LOG_I(TAG, "Tag found, UID length %u, SAK %02X", uid_len, sak);
        if(uid_len != 4 || sak != 0x08) {
            result = SpoolReadNotMfClassic;
            break;
        }

        if(status) status("Reading...\nKeep the\ntag still", context);
        bambu_kdf_derive(uid, uid_len, keys_a, keys_b);
        if(read_sectors(nfc, (const uint8_t(*)[BAMBU_KEY_SIZE])keys_a, data, cancel)) {
            // The card never reveals its keys, so the dump has zeros where they
            // go. Fill in the derived keys to make a complete, reusable dump.
            for(uint8_t s = 0; s < BAMBU_SECTORS; s++) {
                MfClassicSectorTrailer* trailer = mf_classic_get_sector_trailer_by_sector(data, s);
                MfClassicKey key_a, key_b;
                memcpy(key_a.data, keys_a[s], BAMBU_KEY_SIZE);
                memcpy(key_b.data, keys_b[s], BAMBU_KEY_SIZE);
                trailer->key_a = key_a;
                trailer->key_b = key_b;
                mf_classic_set_key_found(data, s, MfClassicKeyTypeA, bit_lib_bytes_to_num_be(key_a.data, 6));
                mf_classic_set_key_found(data, s, MfClassicKeyTypeB, bit_lib_bytes_to_num_be(key_b.data, 6));
            }
            result = SpoolReadOk;
            break;
        }

        // Either the tag moved away or the Bambu keys do not fit. Retry a few
        // times before blaming the keys.
        if(++failures >= 3) {
            result = SpoolReadKeysRejected;
            break;
        }
        if(status) status("Read failed\nHold the\ntag still", context);
        furi_delay_ms(400);
    }

    free(keys_b);
    free(keys_a);
    iso14443_3a_free(tag);
    return *cancel ? SpoolReadCancelled : result;
}
