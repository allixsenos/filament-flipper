#include "bambu_tag.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

static uint16_t le16(const uint8_t* p) {
    return (uint16_t)(p[0] | (p[1] << 8));
}

static uint32_t be32(const uint8_t* p) {
    return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}

static float le_float(const uint8_t* p) {
    float f;
    uint32_t u = (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 |
                 (uint32_t)p[3] << 24;
    memcpy(&f, &u, sizeof(f));
    return f;
}

// Copy a NUL-padded ASCII field, stopping at the first NUL, and trim spaces.
static void ascii_field(const uint8_t* src, size_t len, char* out, size_t out_size) {
    size_t n = 0;
    for(size_t i = 0; i < len && n + 1 < out_size; i++) {
        if(src[i] == 0) break;
        out[n++] = (src[i] >= 0x20 && src[i] < 0x7f) ? (char)src[i] : '?';
    }
    while(n > 0 && out[n - 1] == ' ') {
        n--;
    }
    out[n] = '\0';
}

bool bambu_tag_parse(
    const uint8_t blocks[BAMBU_BLOCKS][BAMBU_BLOCK_SIZE],
    const bool block_read[BAMBU_BLOCKS],
    BambuTag* tag) {
    static const uint8_t required[] = BAMBU_REQUIRED_BLOCKS;
    if(block_read) {
        for(size_t i = 0; i < sizeof(required); i++) {
            if(!block_read[required[i]]) return false;
        }
    }

    memset(tag, 0, sizeof(*tag));
    memcpy(tag->uid, blocks[0], 4);
    ascii_field(&blocks[1][0], 8, tag->variant_id, sizeof(tag->variant_id));
    ascii_field(&blocks[1][8], 8, tag->material_id, sizeof(tag->material_id));
    ascii_field(blocks[2], 16, tag->filament_type, sizeof(tag->filament_type));
    ascii_field(blocks[4], 16, tag->detailed_type, sizeof(tag->detailed_type));

    // Every Bambu material ID starts with "GF" (GFA00, GFG00, GFS02, ...).
    if(strncmp(tag->material_id, "GF", 2) != 0 || !tag->filament_type[0]) return false;

    tag->rgba = be32(&blocks[5][0]);
    tag->weight_g = le16(&blocks[5][4]);
    tag->diameter_mm = le_float(&blocks[5][8]);

    tag->drying_temp_c = le16(&blocks[6][0]);
    tag->drying_hours = le16(&blocks[6][2]);
    tag->bed_temp_type = le16(&blocks[6][4]);
    tag->bed_temp_c = le16(&blocks[6][6]);
    tag->hotend_max_c = le16(&blocks[6][8]);
    tag->hotend_min_c = le16(&blocks[6][10]);

    tag->min_nozzle_mm = le_float(&blocks[8][12]);
    memcpy(tag->tray_uid, blocks[9], 16);
    tag->spool_width_hundredths_mm = le16(&blocks[10][4]);
    ascii_field(blocks[12], 16, tag->production_date, sizeof(tag->production_date));
    tag->length_m = le16(&blocks[14][4]);

    tag->color_count = 1;
    if(blocks[16][0] == 0x02 && blocks[16][1] == 0x00) {
        tag->color_count = (uint8_t)le16(&blocks[16][2]);
        if(tag->color_count == 2) {
            // Stored byte-reversed (ABGR), as parse.py reads it.
            tag->rgba2 = (uint32_t)blocks[16][7] << 24 | (uint32_t)blocks[16][6] << 16 |
                         (uint32_t)blocks[16][5] << 8 | blocks[16][4];
        }
    }
    return true;
}

typedef struct {
    char* buf;
    size_t size;
    size_t len;
} Out;

static void put(Out* o, const char* fmt, ...) {
    if(o->len + 1 >= o->size) return;
    va_list args;
    va_start(args, fmt);
    int n = vsnprintf(o->buf + o->len, o->size - o->len, fmt, args);
    va_end(args);
    if(n > 0) {
        o->len += (size_t)n;
        if(o->len >= o->size) o->len = o->size - 1;
    }
}

static void put_color(Out* o, const char* label, uint32_t rgba) {
    uint8_t alpha = rgba & 0xFF;
    if(alpha == 0xFF) {
        put(o, "%s #%06lX\n", label, (unsigned long)(rgba >> 8));
    } else {
        put(o, "%s #%06lX, %u%% opaque\n", label, (unsigned long)(rgba >> 8), alpha * 100 / 255);
    }
}

// Rounded fixed-point print of a float, avoiding printf float support.
static void put_mm(Out* o, const char* label, float mm) {
    if(!(mm > 0.0f && mm < 100.0f)) {
        put(o, "%s ? mm\n", label);
        return;
    }
    unsigned long hundredths = (unsigned long)(mm * 100.0f + 0.5f);
    put(o, "%s %lu.%02lu mm\n", label, hundredths / 100, hundredths % 100);
}

void bambu_tag_lookup(
    const BambuTag* tag,
    LineSource* bambu,
    LineSource* catalog,
    FilamentInfo* info) {
    FilamentQuery q = {
        .variant_id = tag->variant_id,
        .material_id = tag->material_id,
        .filament_type = tag->filament_type,
        .detailed_type = tag->detailed_type,
        .rgba = tag->rgba,
        .rgba2 = tag->color_count == 2 ? tag->rgba2 : 0,
    };
    filament_db_lookup(&q, bambu, catalog, info);
}

void bambu_tag_title(const BambuTag* tag, const FilamentInfo* info, char* out, size_t out_size) {
    if(info && info->source != NameSourceNone) {
        snprintf(out, out_size, "%s %s", info->product, info->color);
    } else {
        snprintf(
            out,
            out_size,
            "%s",
            tag->detailed_type[0] ? tag->detailed_type : tag->filament_type);
    }
}

void bambu_tag_format(const BambuTag* tag, const FilamentInfo* info, char* out, size_t out_size) {
    Out o = {.buf = out, .size = out_size, .len = 0};
    out[0] = '\0';
    // The color name is the bold title (it is what tells spools apart); the
    // product goes on the next line. Bold text is wide, so keep it short.
    if(info->source != NameSourceNone) {
        put(&o, "\e#%s\n%s\n", info->color, info->product);
        if(info->code[0]) put(&o, "Code %s\n", info->code);
        put(&o, "Name from %s\n", filament_name_source_text(info->source));
        if(info->uncertain) put(&o, "Name is uncertain: several\nnames fit this tag\n");
    } else {
        put(&o, "\e#%s\n", tag->detailed_type[0] ? tag->detailed_type : tag->filament_type);
        put(&o, "Color name not in database\n");
    }

    put_color(&o, tag->color_count == 2 ? "Color 1" : "Color", tag->rgba);
    if(tag->color_count == 2) put_color(&o, "Color 2", tag->rgba2);
    put(&o, "Type %s\n", tag->filament_type);
    if(strcmp(tag->detailed_type, tag->filament_type) != 0) {
        put(&o, "Detail %s\n", tag->detailed_type);
    }
    put(&o, "Variant %s / %s\n", tag->variant_id, tag->material_id);

    put(&o, "\e#Printing\n");
    put(&o, "Hotend %u-%u C\n", tag->hotend_min_c, tag->hotend_max_c);
    if(tag->bed_temp_c) put(&o, "Bed %u C\n", tag->bed_temp_c);
    put_mm(&o, "Nozzle min", tag->min_nozzle_mm);
    if(tag->drying_temp_c) {
        put(&o, "Drying %u C for %u h\n", tag->drying_temp_c, tag->drying_hours);
    }

    put(&o, "\e#Spool\n");
    put(&o, "Filament %u g\n", tag->weight_g);
    if(info->has_catalog && info->spool_g) {
        // Empty spool weight: subtract it when weighing a used spool.
        put(&o, "Empty spool %u g\n", info->spool_g);
        put(&o, "Full spool %u g\n", tag->weight_g + info->spool_g);
    }
    if(info->has_catalog && info->density_milli) {
        put(&o,
            "Density %u.%02u g/cm3\n",
            info->density_milli / 1000,
            (info->density_milli % 1000 + 5) / 10);
    }
    if(tag->length_m) put(&o, "Length %u m\n", tag->length_m);
    put_mm(&o, "Diameter", tag->diameter_mm);
    put(&o,
        "Width %u.%02u mm\n",
        tag->spool_width_hundredths_mm / 100,
        tag->spool_width_hundredths_mm % 100);

    // "2026_01_24_00_20" -> "2026-01-24 00:20"
    const char* d = tag->production_date;
    if(strlen(d) == 16 && d[4] == '_' && d[7] == '_' && d[10] == '_' && d[13] == '_') {
        put(&o, "Made %.4s-%.2s-%.2s %.2s:%.2s\n", d, d + 5, d + 8, d + 11, d + 14);
    } else if(d[0]) {
        put(&o, "Made %s\n", d);
    }

    put(&o, "\e#Tag\n");
    put(&o, "UID %02X%02X%02X%02X\n", tag->uid[0], tag->uid[1], tag->uid[2], tag->uid[3]);
    put(&o, "Tray ");
    for(int i = 0; i < 8; i++) {
        put(&o, "%02X", tag->tray_uid[i]);
    }
    put(&o, "\n     ");
    for(int i = 8; i < 16; i++) {
        put(&o, "%02X", tag->tray_uid[i]);
    }
    put(&o, "\n");
}
