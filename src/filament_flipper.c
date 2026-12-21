// Filament Flipper: read Bambu Lab filament spool RFID tags and show what
// filament they describe, by name.

#include <furi.h>
#include <furi_hal.h>
#include <gui/gui.h>
#include <gui/modules/popup.h>
#include <gui/modules/submenu.h>
#include <gui/modules/widget.h>
#include <gui/view_dispatcher.h>
#include <dialogs/dialogs.h>
#include <notification/notification_messages.h>
#include <storage/storage.h>
#include <nfc/nfc.h>
#include <nfc/nfc_device.h>
#include <nfc/protocols/mf_classic/mf_classic.h>

#include "bambu_tag.h"
#include "db_files.h"
#include "filament_db.h"
#include "spool_reader.h"
#include "tray_scanner.h"
#include "filament_flipper_icons.h"

// Scan screen: the logo on the left, the status text centered in the space to its right.
#define SCAN_TEXT_X 94
#define SCAN_TEXT_Y 38

#define TAG "FilamentFlipper"
#define NFC_DIR EXT_PATH("nfc")
#define REPORT_SIZE 1024

typedef enum {
    ViewMenu,
    ViewPopup,
    ViewResult,
} ViewId;

typedef enum {
    MenuRead,
    MenuScan,
    MenuOpen,
    MenuAbout,
} MenuItem;

typedef enum {
    EventStatus,
    EventReadDone,
    EventSave,
    EventPopupTimeout,
} CustomEvent;

typedef struct {
    Gui* gui;
    ViewDispatcher* view_dispatcher;
    Submenu* menu;
    Popup* popup;
    Widget* widget;
    NotificationApp* notifications;
    DialogsApp* dialogs;
    Storage* storage;

    // Databases: catalog is the SD copy if present, else built in.
    StringSource builtin;
    DbFile catalog_file;
    DbFile bambu_file;
    LineSource catalog;
    LineSource bambu;
    bool catalog_from_sd;
    bool has_bambu;

    Nfc* nfc;
    MfClassicData* dump;
    FuriThread* worker;
    volatile bool cancel;
    bool scanner_mode;
    FuriHalUsbInterface* previous_usb;
    SpoolReadResult read_result;
    char status[64];

    ViewId current_view;
    bool can_save; // the result came from a live scan, not a file
    BambuTag tag;
    FilamentInfo info;
    char report[REPORT_SIZE];
} App;

static void popup_timeout_callback(void* context);

static void switch_to(App* app, ViewId view) {
    app->current_view = view;
    view_dispatcher_switch_to_view(app->view_dispatcher, view);
}

// ---------- result screen ----------

static void result_button_callback(GuiButtonType button, InputType type, void* context) {
    App* app = context;
    if(button == GuiButtonTypeLeft && type == InputTypeShort) {
        view_dispatcher_send_custom_event(app->view_dispatcher, EventSave);
    }
}

static void show_result(App* app) {
    bambu_tag_format(&app->tag, &app->info, app->report, sizeof(app->report));
    widget_reset(app->widget);
    widget_add_text_scroll_element(app->widget, 0, 0, 128, app->can_save ? 51 : 64, app->report);
    if(app->can_save) {
        widget_add_button_element(app->widget, GuiButtonTypeLeft, "Save", result_button_callback, app);
    }
    switch_to(app, ViewResult);
}

static bool decode_dump(App* app) {
    static uint8_t blocks[BAMBU_BLOCKS][BAMBU_BLOCK_SIZE];
    static bool read[BAMBU_BLOCKS];
    for(uint8_t b = 0; b < BAMBU_BLOCKS; b++) {
        memcpy(blocks[b], app->dump->block[b].data, BAMBU_BLOCK_SIZE);
        read[b] = mf_classic_is_block_read(app->dump, b);
    }
    if(!bambu_tag_parse(blocks, read, &app->tag)) return false;
    bambu_tag_lookup(&app->tag, app->has_bambu ? &app->bambu : NULL, &app->catalog, &app->info);
    return true;
}

static void show_message(App* app, const char* header, const char* text, bool back_to_result) {
    popup_reset(app->popup);
    popup_set_header(app->popup, header, 64, 2, AlignCenter, AlignTop);
    popup_set_text(app->popup, text, 64, 32, AlignCenter, AlignCenter);
    popup_set_context(app->popup, app);
    if(back_to_result) {
        popup_set_callback(app->popup, popup_timeout_callback);
        popup_set_timeout(app->popup, 1500);
        popup_enable_timeout(app->popup);
    }
    switch_to(app, ViewPopup);
}

static void save_dump(App* app) {
    char title[96];
    bambu_tag_title(&app->tag, &app->info, title, sizeof(title));

    // File name: "<title>_<UID>.nfc" with only safe characters.
    FuriString* path = furi_string_alloc_printf("%s/", NFC_DIR);
    for(const char* p = title; *p && furi_string_size(path) < 80; p++) {
        char c = *p;
        bool safe = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
                    c == '-';
        furi_string_push_back(path, safe ? c : '_');
    }
    furi_string_cat_printf(
        path,
        "_%02X%02X%02X%02X.nfc",
        app->tag.uid[0],
        app->tag.uid[1],
        app->tag.uid[2],
        app->tag.uid[3]);

    storage_simply_mkdir(app->storage, NFC_DIR);

    NfcDevice* device = nfc_device_alloc();
    nfc_device_set_data(device, NfcProtocolMfClassic, app->dump);
    bool ok = nfc_device_save(device, furi_string_get_cstr(path));
    nfc_device_free(device);

    FURI_LOG_I(TAG, "Save %s: %s", furi_string_get_cstr(path), ok ? "ok" : "failed");
    if(ok) {
        notification_message(app->notifications, &sequence_success);
        // Show only the file name; the folder is always /ext/nfc.
        show_message(app, "Saved to nfc/", furi_string_get_cstr(path) + strlen(NFC_DIR) + 1, true);
    } else {
        notification_message(app->notifications, &sequence_error);
        show_message(app, "Save failed", "Check the SD card", true);
    }
    furi_string_free(path);
}

// ---------- reading ----------

static void reader_status(const char* text, void* context) {
    App* app = context;
    strlcpy(app->status, text, sizeof(app->status));
    view_dispatcher_send_custom_event(app->view_dispatcher, EventStatus);
}

static int32_t reader_thread(void* context) {
    App* app = context;
    if(app->scanner_mode) {
        tray_scanner_run(app->nfc, &app->cancel, app->notifications, reader_status, app);
    } else {
        app->read_result = spool_reader_read(app->nfc, app->dump, &app->cancel, reader_status, app);
    }
    view_dispatcher_send_custom_event(app->view_dispatcher, EventReadDone);
    return 0;
}

static void reader_start(App* app, bool scanner_mode) {
    if(scanner_mode) {
        app->previous_usb = furi_hal_usb_get_config();
        if(!furi_hal_usb_set_config(&usb_hid, NULL)) {
            show_message(app, "USB unavailable", "Close qFlipper\nand try again", false);
            return;
        }
    }
    app->scanner_mode = scanner_mode;
    app->cancel = false;
    mf_classic_reset(app->dump);
    popup_reset(app->popup);
    popup_set_header(
        app->popup, scanner_mode ? "USB tray scanner" : "Read spool tag", 64, 2, AlignCenter, AlignTop);
    popup_set_icon(app->popup, 2, 20, &I_spool_logo_54x36);
    popup_set_text(app->popup, "Starting...", SCAN_TEXT_X, SCAN_TEXT_Y, AlignCenter, AlignCenter);
    switch_to(app, ViewPopup);
    notification_message(app->notifications, &sequence_blink_start_cyan);

    app->worker = furi_thread_alloc_ex("FilamentReader", 4096, reader_thread, app);
    furi_thread_start(app->worker);
}

static void reader_stop(App* app) {
    if(!app->worker) return;
    app->cancel = true;
    furi_thread_join(app->worker);
    furi_thread_free(app->worker);
    app->worker = NULL;
    if(app->scanner_mode) {
        furi_hal_hid_kb_release_all();
        furi_hal_usb_set_config(app->previous_usb, NULL);
        app->scanner_mode = false;
    }
    notification_message(app->notifications, &sequence_blink_stop);
}

static void reader_finished(App* app) {
    bool scanner_mode = app->scanner_mode;
    reader_stop(app);
    if(scanner_mode) {
        switch_to(app, ViewMenu);
        return;
    }
    switch(app->read_result) {
    case SpoolReadOk:
        if(decode_dump(app)) {
            notification_message(app->notifications, &sequence_success);
            app->can_save = true;
            show_result(app);
        } else {
            notification_message(app->notifications, &sequence_error);
            show_message(app, "Not a Bambu tag", "Data does not match\nthe Bambu layout", false);
        }
        break;
    case SpoolReadNotMfClassic:
        notification_message(app->notifications, &sequence_error);
        show_message(app, "Not a Bambu tag", "Not a MIFARE Classic\n1K tag", false);
        break;
    case SpoolReadKeysRejected:
        notification_message(app->notifications, &sequence_error);
        show_message(app, "Not a Bambu tag", "Bambu keys do not\nopen this tag", false);
        break;
    case SpoolReadCancelled:
        switch_to(app, ViewMenu);
        break;
    }
}

// ---------- open a saved file ----------

static void open_path(App* app, const char* path) {
    NfcDevice* device = nfc_device_alloc();
    bool loaded = nfc_device_load(device, path);
    if(loaded && nfc_device_get_protocol(device) == NfcProtocolMfClassic) {
        mf_classic_copy(app->dump, nfc_device_get_data(device, NfcProtocolMfClassic));
        if(decode_dump(app)) {
            app->can_save = false;
            show_result(app);
        } else {
            show_message(app, "Not a Bambu tag", "Missing blocks or\nnot Bambu data", false);
        }
    } else {
        show_message(app, "Cannot open", loaded ? "Not a MIFARE Classic\ndump" : "File did not load", false);
    }
    nfc_device_free(device);
}

static void open_file(App* app) {
    FuriString* path = furi_string_alloc_set(NFC_DIR);
    DialogsFileBrowserOptions options;
    dialog_file_browser_set_basic_options(&options, ".nfc", NULL);
    options.base_path = NFC_DIR;
    options.hide_dot_files = true;

    if(dialog_file_browser_show(app->dialogs, path, path, &options)) {
        open_path(app, furi_string_get_cstr(path));
    }
    furi_string_free(path);
}

// ---------- about ----------

static void about_db(char* out, size_t size, const char* label, LineSource* src, const char* where) {
    DbHeader h;
    if(src && filament_db_header(src, &h)) {
        snprintf(
            out,
            size,
            "\e#%s\n%s\n%s\n%.8s, %s\n%u rows\n",
            label,
            where,
            h.source,
            h.commit,
            h.date,
            h.rows);
    } else {
        snprintf(out, size, "\e#%s\nNot installed. Copy\nbambu.tsv to SD:\napps_data/\nfilament_flipper/\n", label);
    }
}

static void show_about(App* app) {
    char catalog[160], bambu[160];
    about_db(
        catalog,
        sizeof(catalog),
        "Catalog",
        &app->catalog,
        app->catalog_from_sd ? "From SD card" : "Built in");
    about_db(bambu, sizeof(bambu), "Tag map", app->has_bambu ? &app->bambu : NULL, "From SD card");
    snprintf(
        app->report,
        sizeof(app->report),
        "\e#Filament Flipper\n"
        "Reads Bambu Lab spool tags\n"
        "%s%s"
        "\e#Sources\n"
        "Catalog: MeltingSpool/\nSpoolmanDB (MIT)\n"
        "Tag map: queengooborg/\nBambu-Lab-RFID-Library\n(GPL-3.0, optional)\n",
        catalog,
        bambu);
    widget_reset(app->widget);
    widget_add_text_scroll_element(app->widget, 0, 0, 128, 64, app->report);
    app->can_save = false;
    switch_to(app, ViewResult);
}

// ---------- dispatch ----------

static void menu_callback(void* context, uint32_t index) {
    App* app = context;
    switch(index) {
    case MenuRead:
        reader_start(app, false);
        break;
    case MenuScan:
        reader_start(app, true);
        break;
    case MenuOpen:
        open_file(app);
        break;
    case MenuAbout:
        show_about(app);
        break;
    }
}

static bool custom_event_callback(void* context, uint32_t event) {
    App* app = context;
    switch(event) {
    case EventStatus:
        if(app->worker)
            popup_set_text(app->popup, app->status, SCAN_TEXT_X, SCAN_TEXT_Y, AlignCenter, AlignCenter);
        return true;
    case EventReadDone:
        reader_finished(app);
        return true;
    case EventSave:
        save_dump(app);
        return true;
    case EventPopupTimeout:
        show_result(app);
        return true;
    }
    return false;
}

static void popup_timeout_callback(void* context) {
    App* app = context;
    view_dispatcher_send_custom_event(app->view_dispatcher, EventPopupTimeout);
}

static bool navigation_callback(void* context) {
    App* app = context;
    switch(app->current_view) {
    case ViewMenu:
        view_dispatcher_stop(app->view_dispatcher);
        return true;
    case ViewPopup:
        // Back while reading cancels; the worker then reports SpoolReadCancelled.
        if(app->worker) {
            app->cancel = true;
        } else {
            switch_to(app, ViewMenu);
        }
        return true;
    case ViewResult:
        switch_to(app, ViewMenu);
        return true;
    }
    return false;
}

static App* app_alloc(void) {
    App* app = malloc(sizeof(App));
    memset(app, 0, sizeof(App));

    app->gui = furi_record_open(RECORD_GUI);
    app->notifications = furi_record_open(RECORD_NOTIFICATION);
    app->dialogs = furi_record_open(RECORD_DIALOGS);
    app->storage = furi_record_open(RECORD_STORAGE);

    app->catalog_from_sd =
        db_file_open(&app->catalog_file, app->storage, DB_CATALOG_PATH, &app->catalog);
    if(!app->catalog_from_sd) app->catalog = string_source(&app->builtin, catalog_builtin_tsv);
    app->has_bambu = db_file_open(&app->bambu_file, app->storage, DB_BAMBU_PATH, &app->bambu);
    FURI_LOG_I(TAG, "Catalog %s, tag map %s", app->catalog_from_sd ? "SD" : "built in", app->has_bambu ? "SD" : "none");
    app->nfc = nfc_alloc();
    app->dump = mf_classic_alloc();

    app->view_dispatcher = view_dispatcher_alloc();
    view_dispatcher_set_event_callback_context(app->view_dispatcher, app);
    view_dispatcher_set_custom_event_callback(app->view_dispatcher, custom_event_callback);
    view_dispatcher_set_navigation_event_callback(app->view_dispatcher, navigation_callback);
    view_dispatcher_attach_to_gui(app->view_dispatcher, app->gui, ViewDispatcherTypeFullscreen);

    app->menu = submenu_alloc();
    submenu_set_header(app->menu, "Filament Flipper");
    submenu_add_item(app->menu, "Read spool tag", MenuRead, menu_callback, app);
    submenu_add_item(app->menu, "USB tray scanner", MenuScan, menu_callback, app);
    submenu_add_item(app->menu, "Open saved .nfc", MenuOpen, menu_callback, app);
    submenu_add_item(app->menu, "About database", MenuAbout, menu_callback, app);
    view_dispatcher_add_view(app->view_dispatcher, ViewMenu, submenu_get_view(app->menu));

    app->popup = popup_alloc();
    view_dispatcher_add_view(app->view_dispatcher, ViewPopup, popup_get_view(app->popup));

    app->widget = widget_alloc();
    view_dispatcher_add_view(app->view_dispatcher, ViewResult, widget_get_view(app->widget));

    return app;
}

static void app_free(App* app) {
    reader_stop(app);
    view_dispatcher_remove_view(app->view_dispatcher, ViewMenu);
    view_dispatcher_remove_view(app->view_dispatcher, ViewPopup);
    view_dispatcher_remove_view(app->view_dispatcher, ViewResult);
    submenu_free(app->menu);
    popup_free(app->popup);
    widget_free(app->widget);
    view_dispatcher_free(app->view_dispatcher);

    mf_classic_free(app->dump);
    nfc_free(app->nfc);
    db_file_close(&app->bambu_file);
    db_file_close(&app->catalog_file);
    furi_record_close(RECORD_STORAGE);
    furi_record_close(RECORD_DIALOGS);
    furi_record_close(RECORD_NOTIFICATION);
    furi_record_close(RECORD_GUI);
    free(app);
}

// p is an optional .nfc path, passed when the app is started with a file
// (for example "Run in app" from the Archive). Back from its result goes to the menu.
int32_t filament_flipper_app(void* p) {
    const char* path = p;
    App* app = app_alloc();
    switch_to(app, ViewMenu);
    if(path && path[0]) open_path(app, path);
    view_dispatcher_run(app->view_dispatcher);
    app_free(app);
    return 0;
}
