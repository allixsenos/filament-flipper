#pragma once

#include <storage/storage.h>
#include <toolbox/stream/file_stream.h>

#include "filament_db.h"

#define DB_DIR EXT_PATH("apps_data/filament_flipper")
#define DB_CATALOG_PATH DB_DIR "/catalog.tsv"
#define DB_BAMBU_PATH DB_DIR "/bambu.tsv"

// A TSV database read line by line from the SD card.
typedef struct {
    Stream* stream;
    FuriString* line;
} DbFile;

// Opens path if it exists. Returns false (and leaves *src unusable) if not.
bool db_file_open(DbFile* file, Storage* storage, const char* path, LineSource* src);
void db_file_close(DbFile* file);
