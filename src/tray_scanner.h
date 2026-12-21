#pragma once

#include <furi.h>
#include <nfc/nfc.h>
#include <notification/notification_messages.h>

// Continuously read tray UIDs and type them over USB HID until cancelled.
// The caller must select USB HID mode before starting the scanner.
void tray_scanner_run(
    Nfc* nfc,
    volatile bool* cancel,
    NotificationApp* notifications,
    void (*status)(const char* text, void* context),
    void* context);
