#include "filament_db.h"

#include <ctype.h>
#include <stdlib.h>
#include <string.h>

#define LINE_SIZE 192
#define MAX_FIELDS 8

// ---------- line sources ----------

static bool string_next(void* ctx, char* buf, size_t size) {
    StringSource* s = ctx;
    if(!*s->pos) return false;
    size_t n = 0;
    while(*s->pos && *s->pos != '\n') {
        if(n + 1 < size) buf[n++] = *s->pos;
        s->pos++;
    }
    if(*s->pos == '\n') s->pos++;
    buf[n] = '\0';
    return true;
}

static void string_reset(void* ctx) {
    StringSource* s = ctx;
    s->pos = s->text;
}

LineSource string_source(StringSource* state, const char* text) {
    state->text = text;
    state->pos = text;
    return (LineSource){.next = string_next, .reset = string_reset, .ctx = state};
}

// ---------- helpers ----------

// Split a line on tabs in place. Returns the number of fields.
static int split(char* line, char* fields[MAX_FIELDS]) {
    int n = 0;
    fields[n++] = line;
    for(char* p = line; *p && n < MAX_FIELDS; p++) {
        if(*p == '\t') {
            *p = '\0';
            fields[n++] = p + 1;
        }
    }
    return n;
}

static void copy(char* dst, size_t size, const char* src) {
    strncpy(dst, src, size - 1);
    dst[size - 1] = '\0';
}

// "A00-K00" and "A00-K0" name the same color. Mirrors normalize_variant()
// in tools/build_db.py.
static void normalize_variant(const char* in, char* out, size_t size) {
    const char* dash = strchr(in, '-');
    if(!dash || !isalpha((unsigned char)dash[1])) {
        copy(out, size, in);
        return;
    }
    size_t o = 0;
    for(const char* p = in; p <= dash + 1 && o + 1 < size; p++) {
        out[o++] = *p;
    }
    const char* d = dash + 2;
    while(d[0] == '0' && isdigit((unsigned char)d[1])) {
        d++;
    }
    while(*d && o + 1 < size) {
        out[o++] = *d++;
    }
    out[o] = '\0';
}

// Lowercase letters, digits and '+' only, so "PLA Silk+" != "PLA Silk"
// and "Support For PLA" == "Support for PLA".
static void norm(const char* in, char* out, size_t size) {
    size_t o = 0;
    for(; *in && o + 1 < size; in++) {
        unsigned char c = (unsigned char)*in;
        if(isalnum(c) || c == '+') out[o++] = (char)tolower(c);
    }
    out[o] = '\0';
}

static bool starts_with(const char* s, const char* prefix) {
    return strncmp(s, prefix, strlen(prefix)) == 0;
}

// Is the 6-digit hex of rgba in a comma-separated hex list?
static bool hex_in(uint32_t rgba, const char* list) {
    char want[7];
    static const char digits[] = "0123456789ABCDEF";
    uint32_t rgb = rgba >> 8;
    for(int i = 5; i >= 0; i--) {
        want[i] = digits[rgb & 0xF];
        rgb >>= 4;
    }
    want[6] = '\0';
    for(const char* p = list; *p;) {
        if(strncmp(p, want, 6) == 0 && (p[6] == ',' || p[6] == '\0')) return true;
        const char* comma = strchr(p, ',');
        if(!comma) break;
        p = comma + 1;
    }
    return false;
}

// ---------- header ----------

bool filament_db_header(LineSource* src, DbHeader* header) {
    char line[LINE_SIZE];
    char* f[MAX_FIELDS];
    memset(header, 0, sizeof(*header));
    src->reset(src->ctx);
    if(!src->next(src->ctx, line, sizeof(line)) || line[0] != '#') return false;
    if(split(line, f) < 5) return false;
    header->present = true;
    copy(header->source, sizeof(header->source), f[1]);
    copy(header->commit, sizeof(header->commit), f[2]);
    copy(header->date, sizeof(header->date), f[3]);
    header->rows = (uint16_t)strtoul(f[4], NULL, 10);
    return true;
}

// ---------- tag map (bambu.tsv) ----------

typedef struct {
    bool found;
    bool uncertain;
    char product[40];
    char color[48];
    char code[8];
} Candidate;

static void consider(Candidate* c, const char* product, const char* color, const char* code, bool ambiguous) {
    if(!c->found) {
        c->found = true;
        c->uncertain = ambiguous;
        copy(c->product, sizeof(c->product), product);
        copy(c->color, sizeof(c->color), color);
        copy(c->code, sizeof(c->code), code);
    } else if(strcmp(c->product, product) != 0 || strcmp(c->color, color) != 0) {
        c->uncertain = true;
    }
}

static void lookup_bambu(const FilamentQuery* q, LineSource* src, FilamentInfo* info) {
    // Tiers in order of preference; one pass fills all four.
    Candidate tiers[4];
    memset(tiers, 0, sizeof(tiers));
    char variant[16];
    normalize_variant(q->variant_id, variant, sizeof(variant));

    char line[LINE_SIZE];
    char* f[MAX_FIELDS];
    src->reset(src->ctx);
    while(src->next(src->ctx, line, sizeof(line))) {
        if(line[0] == '#' || split(line, f) < 8) continue;
        // variant material_id rgba rgba2 flags product color code
        bool has_color = strchr(f[4], 'C') != NULL;
        bool ambiguous = strchr(f[4], 'A') != NULL;
        uint32_t rgba = (uint32_t)strtoul(f[2], NULL, 16);
        uint32_t rgba2 = (uint32_t)strtoul(f[3], NULL, 16);
        bool same_variant = strcmp(f[0], variant) == 0;
        bool same_material = strcmp(f[1], q->material_id) == 0;

        if(has_color && same_variant && same_material && rgba == q->rgba && rgba2 == q->rgba2)
            consider(&tiers[0], f[5], f[6], f[7], ambiguous);
        if(has_color && same_variant && same_material && rgba == q->rgba)
            consider(&tiers[1], f[5], f[6], f[7], ambiguous);
        if(same_variant && (!has_color || same_material))
            consider(&tiers[2], f[5], f[6], f[7], ambiguous);
        if(has_color && q->material_id[0] && same_material && rgba == q->rgba && rgba2 == q->rgba2)
            consider(&tiers[3], f[5], f[6], f[7], ambiguous);
    }

    static const NameSource sources[4] = {
        NameSourceBambuExact,
        NameSourceBambuVariantColor,
        NameSourceBambuVariant,
        NameSourceBambuMaterialColor,
    };
    for(int t = 0; t < 4; t++) {
        if(!tiers[t].found) continue;
        info->source = sources[t];
        info->uncertain = tiers[t].uncertain;
        copy(info->product, sizeof(info->product), tiers[t].product);
        copy(info->color, sizeof(info->color), tiers[t].color);
        copy(info->code, sizeof(info->code), tiers[t].code);
        return;
    }
}

// ---------- catalog (SpoolmanDB) ----------

// How well a catalog product names the tag's detailed type.
// 3: same ("PLA Basic"), 2: one extends the other ("PLA Metal" / "PLA Metallic"),
// 1: catalog row is the bare material ("PLA"), 0: a different product line.
static int line_score(const char* material, const char* product, const char* detailed) {
    char p[48], d[48], m[24];
    norm(product, p, sizeof(p));
    norm(detailed, d, sizeof(d));
    norm(material, m, sizeof(m));
    if(strcmp(p, d) == 0) return 3;
    if(strcmp(p, m) == 0) return 1;
    size_t shorter = strlen(p) < strlen(d) ? strlen(p) : strlen(d);
    if(shorter > strlen(m) && (starts_with(p, d) || starts_with(d, p))) return 2;
    return 0;
}

static void fill_catalog(FilamentInfo* info, char* f[MAX_FIELDS]) {
    info->has_catalog = true;
    info->spool_g = (uint16_t)strtoul(f[5], NULL, 10);
    info->density_milli = (uint16_t)strtoul(f[6], NULL, 10);
}

static void lookup_catalog(const FilamentQuery* q, LineSource* src, FilamentInfo* info) {
    char line[LINE_SIZE];
    char* f[MAX_FIELDS];
    char type[24];
    norm(q->filament_type, type, sizeof(type));

    Candidate best;
    memset(&best, 0, sizeof(best));
    int best_score = -1;
    uint16_t best_spool = 0, best_density = 0;

    src->reset(src->ctx);
    while(src->next(src->ctx, line, sizeof(line))) {
        if(line[0] == '#' || split(line, f) < 7) continue;
        // material product color hexes code spool_g density_milli

        if(info->source != NameSourceNone) {
            // Name already known from the tag map: only enrich, by code.
            if(info->code[0] && strcmp(f[4], info->code) == 0) {
                fill_catalog(info, f);
                return;
            }
            continue;
        }

        char material[24];
        norm(f[0], material, sizeof(material));
        if(!type[0] || !(starts_with(material, type) || starts_with(type, material))) continue;
        if(!hex_in(q->rgba, f[3])) continue;
        if(q->rgba2 && !hex_in(q->rgba2, f[3])) continue;

        int score = line_score(f[0], f[1], q->detailed_type);
        // A gradient or dual-color row lists several hexes. One of them
        // matching a single-color tag (white vs "Arctic Whisper") is a
        // coincidence unless the product line matches too.
        if(!q->rgba2 && strchr(f[3], ',') && score < 2) continue;
        if(score > best_score) {
            memset(&best, 0, sizeof(best));
            best_score = score;
            best_spool = (uint16_t)strtoul(f[5], NULL, 10);
            best_density = (uint16_t)strtoul(f[6], NULL, 10);
        }
        if(score == best_score) consider(&best, f[1], f[2], f[4], false);
    }

    if(info->source == NameSourceNone && best.found) {
        info->source = NameSourceCatalog;
        // A match on a different product line is a guess; say so.
        info->uncertain = best.uncertain || best_score == 0;
        copy(info->product, sizeof(info->product), best.product);
        copy(info->color, sizeof(info->color), best.color);
        copy(info->code, sizeof(info->code), best.code);
        info->has_catalog = true;
        info->spool_g = best_spool;
        info->density_milli = best_density;
    }
}

void filament_db_lookup(
    const FilamentQuery* query,
    LineSource* bambu,
    LineSource* catalog,
    FilamentInfo* info) {
    memset(info, 0, sizeof(*info));
    if(bambu) lookup_bambu(query, bambu, info);
    lookup_catalog(query, catalog, info);
}

const char* filament_name_source_text(NameSource source) {
    switch(source) {
    case NameSourceBambuExact:
        return "tag map, exact";
    case NameSourceBambuVariantColor:
        return "tag map, variant + color";
    case NameSourceBambuVariant:
        return "tag map, variant only";
    case NameSourceBambuMaterialColor:
        return "tag map, material + color";
    case NameSourceCatalog:
        return "catalog";
    default:
        return "none";
    }
}
