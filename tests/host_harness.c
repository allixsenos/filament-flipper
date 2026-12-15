// Host-side harness: runs the app's KDF, parser and lookup on a stream of
// 1 KB MIFARE Classic dumps (stdin), one tab-separated line per dump.
// tools/host_test.py drives it with every dump in the RFID library.
//
//   host_harness [--bambu FILE] [--catalog FILE] [--show]
//
// Without --catalog the built-in catalog is used.
// Output columns: kdf  parsed  source  uncertain  product  color  code

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../src/bambu_kdf.h"
#include "../src/bambu_tag.h"
#include "../src/filament_db.h"

typedef struct {
    FILE* f;
} FileSource;

static bool file_next(void* ctx, char* buf, size_t size) {
    FileSource* s = ctx;
    if(!fgets(buf, (int)size, s->f)) return false;
    buf[strcspn(buf, "\r\n")] = '\0';
    return true;
}

static void file_reset(void* ctx) {
    FileSource* s = ctx;
    rewind(s->f);
}

static LineSource open_source(FileSource* s, const char* path) {
    s->f = fopen(path, "r");
    if(!s->f) {
        perror(path);
        exit(2);
    }
    return (LineSource){.next = file_next, .reset = file_reset, .ctx = s};
}

static const char* kdf_check(const uint8_t blocks[BAMBU_BLOCKS][BAMBU_BLOCK_SIZE]) {
    uint8_t keys_a[BAMBU_SECTORS][BAMBU_KEY_SIZE];
    uint8_t keys_b[BAMBU_SECTORS][BAMBU_KEY_SIZE];
    bambu_kdf_derive(blocks[0], 4, keys_a, keys_b);
    // Some dumps lack one of the keys (all zeros); compare only the ones present.
    static const uint8_t zero[6] = {0};
    bool any = false;
    for(int s = 0; s < BAMBU_SECTORS; s++) {
        const uint8_t* t = blocks[s * 4 + 3];
        if(memcmp(t, zero, 6) != 0) {
            any = true;
            if(memcmp(t, keys_a[s], 6) != 0) return "MISMATCH";
        }
        if(memcmp(t + 10, zero, 6) != 0) {
            any = true;
            if(memcmp(t + 10, keys_b[s], 6) != 0) return "MISMATCH";
        }
    }
    return any ? "ok" : "-";
}

int main(int argc, char** argv) {
    FileSource bambu_file = {0}, catalog_file = {0};
    StringSource builtin;
    LineSource bambu_src;
    LineSource catalog_src = string_source(&builtin, catalog_builtin_tsv);
    LineSource* bambu = NULL;
    bool show = false;

    for(int i = 1; i < argc; i++) {
        if(strcmp(argv[i], "--bambu") == 0 && i + 1 < argc) {
            bambu_src = open_source(&bambu_file, argv[++i]);
            bambu = &bambu_src;
        } else if(strcmp(argv[i], "--catalog") == 0 && i + 1 < argc) {
            catalog_src = open_source(&catalog_file, argv[++i]);
        } else if(strcmp(argv[i], "--show") == 0) {
            show = true;
        }
    }

    uint8_t blocks[BAMBU_BLOCKS][BAMBU_BLOCK_SIZE];
    while(fread(blocks, sizeof(blocks), 1, stdin) == 1) {
        const char* kdf = kdf_check(blocks);
        BambuTag tag;
        if(!bambu_tag_parse(blocks, NULL, &tag)) {
            printf("%s\tunparsed\t\t\t\t\t\n", kdf);
            continue;
        }
        FilamentInfo info;
        bambu_tag_lookup(&tag, bambu, &catalog_src, &info);
        printf(
            "%s\tparsed\t%s\t%d\t%s\t%s\t%s\n",
            kdf,
            filament_name_source_text(info.source),
            info.uncertain,
            info.product,
            info.color,
            info.code);
        if(show) {
            char report[1024];
            bambu_tag_format(&tag, &info, report, sizeof(report));
            printf("%s\n", report);
        }
    }
    return 0;
}
