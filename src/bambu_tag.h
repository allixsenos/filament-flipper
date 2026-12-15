#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "filament_db.h"

#define BAMBU_BLOCK_SIZE 16
#define BAMBU_BLOCKS 64

// Decoded Bambu Lab spool tag. Layout from parse.py in
// queengooborg/Bambu-Lab-RFID-Library and the Bambu-Lab-RFID-Tag-Guide.
typedef struct {
    uint8_t uid[4];
    char variant_id[9]; // block 1, bytes 0-7: "A00-K0"
    char material_id[9]; // block 1, bytes 8-15: "GFA00"
    char filament_type[17]; // block 2: "PLA"
    char detailed_type[17]; // block 4: "PLA Basic"
    uint32_t rgba; // block 5, bytes 0-3
    uint8_t color_count; // block 16, 1 or 2
    uint32_t rgba2; // block 16, bytes 4-7 reversed, when color_count is 2
    uint16_t weight_g; // block 5, bytes 4-5
    float diameter_mm; // block 5, bytes 8-11
    uint16_t drying_temp_c; // block 6, bytes 0-1
    uint16_t drying_hours; // block 6, bytes 2-3
    uint16_t bed_temp_type; // block 6, bytes 4-5
    uint16_t bed_temp_c; // block 6, bytes 6-7
    uint16_t hotend_max_c; // block 6, bytes 8-9
    uint16_t hotend_min_c; // block 6, bytes 10-11
    float min_nozzle_mm; // block 8, bytes 12-15
    uint8_t tray_uid[16]; // block 9
    uint16_t spool_width_hundredths_mm; // block 10, bytes 4-5
    char production_date[17]; // block 12: "2026_01_24_00_20"
    uint16_t length_m; // block 14, bytes 4-5
} BambuTag;

// Blocks the parser needs. A dump missing any of these cannot be decoded.
#define BAMBU_REQUIRED_BLOCKS {0, 1, 2, 4, 5, 6, 8, 9, 10, 12, 14, 16}

// blocks: the 64 blocks of a MIFARE Classic 1K dump.
// block_read: which blocks hold real data. NULL means all of them.
// Returns false if a required block is missing or the data is not a Bambu tag.
bool bambu_tag_parse(
    const uint8_t blocks[BAMBU_BLOCKS][BAMBU_BLOCK_SIZE],
    const bool block_read[BAMBU_BLOCKS],
    BambuTag* tag);

// Look the tag up. bambu (the optional tag map) may be NULL.
void bambu_tag_lookup(
    const BambuTag* tag,
    LineSource* bambu,
    LineSource* catalog,
    FilamentInfo* info);

// Human-readable product and color name, e.g. "PLA Basic Black".
void bambu_tag_title(const BambuTag* tag, const FilamentInfo* info, char* out, size_t out_size);

// Multi-line report for the Flipper widget. Lines starting with "\e#" render bold.
void bambu_tag_format(const BambuTag* tag, const FilamentInfo* info, char* out, size_t out_size);
