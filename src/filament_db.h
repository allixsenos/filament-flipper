#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// Filament lookup over two TSV databases (see tools/build_db.py):
//   catalog  Bambu filaments from SpoolmanDB. Built in, can be replaced from SD.
//   bambu    Optional tag map from the Bambu RFID library, read from SD.

// A source of text lines. next() copies one line without its newline into
// buf and returns false at the end. reset() starts again from the top.
typedef struct {
    bool (*next)(void* ctx, char* buf, size_t size);
    void (*reset)(void* ctx);
    void* ctx;
} LineSource;

// Line source over an in-memory string (the built-in catalog).
typedef struct {
    const char* text;
    const char* pos;
} StringSource;
LineSource string_source(StringSource* state, const char* text);

extern const char* const catalog_builtin_tsv;

typedef enum {
    NameSourceNone,
    NameSourceBambuExact, // tag map: variant, material and color match
    NameSourceBambuVariantColor, // tag map: variant and main color match
    NameSourceBambuVariant, // tag map: variant matches, color does not
    NameSourceBambuMaterialColor, // tag map: material ID and color match
    NameSourceCatalog, // catalog: product line and color hex match
} NameSource;

// What the tag itself says, as the lookup needs it.
typedef struct {
    const char* variant_id; // "A00-K0"
    const char* material_id; // "GFA00"
    const char* filament_type; // "PLA"
    const char* detailed_type; // "PLA Basic"
    uint32_t rgba;
    uint32_t rgba2; // 0 unless dual color
} FilamentQuery;

typedef struct {
    NameSource source;
    bool uncertain; // several names fit the tag equally well
    char product[40]; // "PLA Basic"
    char color[48]; // "Black"
    char code[8]; // "10101", empty if unknown
    bool has_catalog; // the catalog fields below are filled
    uint16_t spool_g; // empty spool weight
    uint16_t density_milli; // g/cm3 x 1000
} FilamentInfo;

// Database header: the first line of each TSV file.
typedef struct {
    bool present;
    char source[32];
    char commit[12];
    char date[12];
    uint16_t rows;
} DbHeader;

bool filament_db_header(LineSource* src, DbHeader* header);

// bambu may be NULL. catalog must not be NULL.
void filament_db_lookup(
    const FilamentQuery* query,
    LineSource* bambu,
    LineSource* catalog,
    FilamentInfo* info);

const char* filament_name_source_text(NameSource source);
