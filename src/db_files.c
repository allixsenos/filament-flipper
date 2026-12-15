#include "db_files.h"

static bool db_file_next(void* ctx, char* buf, size_t size) {
    DbFile* file = ctx;
    if(!stream_read_line(file->stream, file->line)) return false;
    furi_string_trim(file->line, "\r\n");
    strlcpy(buf, furi_string_get_cstr(file->line), size);
    return true;
}

static void db_file_reset(void* ctx) {
    DbFile* file = ctx;
    stream_rewind(file->stream);
}

bool db_file_open(DbFile* file, Storage* storage, const char* path, LineSource* src) {
    file->stream = NULL;
    file->line = NULL;
    if(!storage_file_exists(storage, path)) return false;
    file->stream = file_stream_alloc(storage);
    if(!file_stream_open(file->stream, path, FSAM_READ, FSOM_OPEN_EXISTING)) {
        stream_free(file->stream);
        file->stream = NULL;
        return false;
    }
    file->line = furi_string_alloc();
    *src = (LineSource){.next = db_file_next, .reset = db_file_reset, .ctx = file};
    return true;
}

void db_file_close(DbFile* file) {
    if(file->stream) {
        file_stream_close(file->stream);
        stream_free(file->stream);
        file->stream = NULL;
    }
    if(file->line) {
        furi_string_free(file->line);
        file->line = NULL;
    }
}
