// Persist playback checkpoints without Plex credentials. GPL-3.0-or-later.
#if !defined(_WIN32) && !defined(_POSIX_C_SOURCE)
#define _POSIX_C_SOURCE 200809L
#endif
#include "resume_store.h"

#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#include <sys/stat.h>
#include <windows.h>
#else
#include <unistd.h>
#endif

#define PV_RESUME_MAGIC "PlexVideo Resume 1\n"
#define PV_RESUME_LINE_CAP 1536
#define PV_RESUME_PATH_CAP 1024

static int bounded_string(const char *text, size_t capacity) {
    if (!text) return 0;
    for (size_t i = 0; i < capacity; ++i)
        if (!text[i]) return 1;
    return 0;
}

static int valid_id(const char id[40]) {
    if (!bounded_string(id, 40) || !*id) return 0;
    return id[strspn(id, "0123456789")] == '\0';
}

static int valid_server(const char *server) {
    if (!bounded_string(server, sizeof ((struct pv_resume_entry *)0)->server)) return 0;
    const char *host = !strncmp(server, "https://", 8) ? server + 8 :
                       !strncmp(server, "http://", 7) ? server + 7 : NULL;
    if (!host || !*host || *host == '/' || *host == ':') return 0;
    for (const unsigned char *c = (const unsigned char *)host; *c; ++c)
        if (*c <= 32 || *c >= 127 || strchr("@?#\\", *c)) return 0;
    return 1;
}

static int valid_entry(const struct pv_resume_entry *entry) {
    const struct pv_item *item = &entry->item;
    const struct pv_episode_position *position = &entry->position;
    if (entry->seconds <= 0 || !valid_server(entry->server) || !valid_id(item->id) ||
        !bounded_string(item->title, sizeof item->title) || !item->title[0])
        return 0;
    if (item->kind == PV_MOVIE)
        return !position->show_id[0] && !position->show_title[0] && !position->season.id[0] &&
               !position->season.title[0] && !position->season_index && !position->episode_index;
    return item->kind == PV_EPISODE && position->season.kind == PV_SEASON &&
           valid_id(position->show_id) && valid_id(position->season.id) &&
           bounded_string(position->show_title, sizeof position->show_title) &&
           bounded_string(position->season.title, sizeof position->season.title) &&
           position->season_index >= -1 && position->episode_index >= -1;
}

static int find_index(const struct pv_resume_store *store, const char *server, const char *id) {
    if (!store || store->count < 0 || store->count > PV_RESUME_LIMIT || !server || !id) return -1;
    for (int i = 0; i < store->count; ++i) {
        const struct pv_resume_entry *entry = &store->entries[i];
        if (!strcmp(entry->server, server) && !strcmp(entry->item.id, id)) return i;
    }
    return -1;
}

const struct pv_resume_entry *pv_resume_find(const struct pv_resume_store *store,
                                             const char *server, const char *id) {
    int index = find_index(store, server, id);
    return index >= 0 ? &store->entries[index] : NULL;
}

int pv_resume_put(struct pv_resume_store *store, const char *server, const struct pv_item *item,
                  const struct pv_episode_position *position, int seconds) {
    if (!store || store->count < 0 || store->count > PV_RESUME_LIMIT || !item || !valid_server(server)) return 0;
    struct pv_resume_entry entry = {.item = *item, .seconds = seconds};
    memcpy(entry.server, server, strlen(server) + 1);
    if (item->kind == PV_EPISODE && position) entry.position = *position;
    if (!valid_entry(&entry)) return 0;

    int index = find_index(store, server, item->id);
    if (index == 0) {
        const struct pv_resume_entry *old = &store->entries[0];
        const struct pv_episode_position *before = &old->position, *after = &entry.position;
        if (old->seconds == seconds && old->item.kind == item->kind && !strcmp(old->item.title, item->title) &&
            before->season_index == after->season_index && before->episode_index == after->episode_index &&
            !strcmp(before->show_id, after->show_id) && !strcmp(before->show_title, after->show_title) &&
            !strcmp(before->season.id, after->season.id) &&
            !strcmp(before->season.title, after->season.title)) return 0;
    }
    if (index < 0) {
        if (store->count < PV_RESUME_LIMIT) ++store->count;
        index = store->count - 1;
    }
    memmove(store->entries + 1, store->entries, (size_t)index * sizeof entry);
    store->entries[0] = entry;
    return 1;
}

int pv_resume_remove(struct pv_resume_store *store, const char *server, const char *id) {
    int index = find_index(store, server, id);
    if (index < 0) return 0;
    --store->count;
    memmove(store->entries + index, store->entries + index + 1,
            (size_t)(store->count - index) * sizeof store->entries[0]);
    return 1;
}

void pv_resume_page(const struct pv_resume_store *store, const char *server, int offset,
                    struct pv_page *page) {
    if (!page) return;
    *page = (struct pv_page){0};
    if (!store || store->count < 0 || store->count > PV_RESUME_LIMIT || !server || offset < 0) return;
    for (int i = 0; i < store->count; ++i) {
        const struct pv_resume_entry *entry = &store->entries[i];
        if (strcmp(entry->server, server)) continue;
        if (page->total >= offset && page->count < PV_PAGE_SIZE)
            page->items[page->count++] = entry->item;
        ++page->total;
    }
}

// Tab-separated records use hex for titles so title bytes cannot change the field layout.
static int digit(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    return -1;
}

static int read_title(const char *field, char *title, size_t capacity) {
    size_t length = strlen(field);
    if (length % 2 || length / 2 >= capacity) return -1;
    for (size_t i = 0; i < length / 2; ++i) {
        int high = digit(field[2 * i]), low = digit(field[2 * i + 1]);
        if (high < 0 || low < 0 || (!high && !low)) return -1;
        title[i] = (char)(high * 16 + low);
    }
    title[length / 2] = '\0';
    return 0;
}

static int read_int(const char *field, int *value) {
    if (!*field) return -1;
    int result = 0;
    for (const char *c = field; *c; ++c) {
        if (*c < '0' || *c > '9' || result > (INT_MAX - (*c - '0')) / 10) return -1;
        result = result * 10 + (*c - '0');
    }
    *value = result;
    return 0;
}

static int read_index(const char *field, int *value) {
    if (!strcmp(field, "-1")) {
        *value = -1;
        return 0;
    }
    return read_int(field, value);
}

static int copy_field(char *dest, size_t capacity, const char *field) {
    size_t length = strlen(field);
    if (length >= capacity) return -1;
    memcpy(dest, field, length + 1);
    return 0;
}

static int read_record(char *line, struct pv_resume_entry *out) {
    char *end = strchr(line, '\n');
    if (!end || end[1]) return -1;
    *end = '\0';
    char *fields[11] = {line};
    for (size_t i = 1; i < sizeof fields / sizeof fields[0]; ++i) {
        char *sep = strchr(fields[i - 1], '\t');
        if (!sep) return -1;
        *sep = '\0';
        fields[i] = sep + 1;
    }
    if (strchr(fields[10], '\t')) return -1;

    struct pv_resume_entry record = {0};
    struct pv_episode_position *position = &record.position;
    int kind;
    if (copy_field(record.server, sizeof record.server, fields[0]) ||
        copy_field(record.item.id, sizeof record.item.id, fields[1]) ||
        read_int(fields[2], &kind) || (kind != PV_MOVIE && kind != PV_EPISODE) ||
        read_int(fields[3], &record.seconds) ||
        read_title(fields[4], record.item.title, sizeof record.item.title) ||
        copy_field(position->show_id, sizeof position->show_id, fields[5]) ||
        copy_field(position->season.id, sizeof position->season.id, fields[6]) ||
        read_index(fields[7], &position->season_index) ||
        read_index(fields[8], &position->episode_index) ||
        read_title(fields[9], position->season.title, sizeof position->season.title) ||
        read_title(fields[10], position->show_title, sizeof position->show_title)) return -1;
    record.item.kind = (enum pv_item_kind)kind;
    if (kind == PV_EPISODE) position->season.kind = PV_SEASON;
    if (!valid_entry(&record)) return -1;
    *out = record;
    return 0;
}

int pv_resume_load(const char *path, struct pv_resume_store *store) {
    if (!path || !store) return -1;
    store->count = 0;
    FILE *file = fopen(path, "rb");
    if (!file) return errno == ENOENT ? 0 : -1;
    char line[PV_RESUME_LINE_CAP];
    int complete = fgets(line, sizeof line, file) && !strcmp(line, PV_RESUME_MAGIC);
    while (complete && fgets(line, sizeof line, file)) {
        struct pv_resume_entry entry;
        if (store->count == PV_RESUME_LIMIT || read_record(line, &entry) ||
            find_index(store, entry.server, entry.item.id) >= 0) {
            complete = 0;
            break;
        }
        store->entries[store->count++] = entry;
    }
    if (ferror(file)) complete = 0;
    if (fclose(file)) complete = 0;
    if (complete) return 0;
    store->count = 0;
    return -1;
}

static int write_title(FILE *file, const char *title) {
    static const char hex[] = "0123456789abcdef";
    for (const unsigned char *c = (const unsigned char *)title; *c; ++c)
        if (fputc(hex[*c >> 4], file) == EOF || fputc(hex[*c & 15], file) == EOF) return -1;
    return 0;
}

static int write_record(FILE *file, const struct pv_resume_entry *entry) {
    const struct pv_episode_position *position = &entry->position;
    return fprintf(file, "%s\t%s\t%d\t%d\t", entry->server, entry->item.id,
                   (int)entry->item.kind, entry->seconds) < 0 ||
           write_title(file, entry->item.title) ||
           fprintf(file, "\t%s\t%s\t%d\t%d\t", position->show_id, position->season.id,
                   position->season_index, position->episode_index) < 0 ||
           write_title(file, position->season.title) ||
           fputc('\t', file) == EOF ||
           write_title(file, position->show_title) ||
           fputc('\n', file) == EOF;
}

// Publish a complete replacement from the same directory, as in Plexify's atomic_file.h.
static FILE *open_temporary(const char *path, char temporary[PV_RESUME_PATH_CAP]) {
    int length = snprintf(temporary, PV_RESUME_PATH_CAP, "%s.tmp.XXXXXX", path);
    if (length < 0 || length >= PV_RESUME_PATH_CAP) return NULL;
#ifdef _WIN32
    if (_mktemp_s(temporary, (size_t)length + 1)) return NULL;
    int fd = _open(temporary, _O_CREAT | _O_EXCL | _O_WRONLY | _O_BINARY, _S_IREAD | _S_IWRITE);
    if (fd < 0) return NULL;
    FILE *file = _fdopen(fd, "wb");
    if (!file) _close(fd);
#else
    int fd = mkstemp(temporary);
    if (fd < 0) return NULL;
    FILE *file = fdopen(fd, "wb");
    if (!file) close(fd);
#endif
    if (!file) remove(temporary);
    return file;
}

int pv_resume_save(const char *path, const struct pv_resume_store *store) {
    if (!path || !*path || !store || store->count < 0 || store->count > PV_RESUME_LIMIT) return -1;
    for (int i = 0; i < store->count; ++i)
        if (!valid_entry(&store->entries[i])) return -1;
    char temporary[PV_RESUME_PATH_CAP];
    FILE *file = open_temporary(path, temporary);
    if (!file) return -1;
    int complete = fputs(PV_RESUME_MAGIC, file) != EOF;
    for (int i = 0; complete && i < store->count; ++i)
        complete = !write_record(file, &store->entries[i]);
    if (complete && fflush(file)) complete = 0;
#ifdef _WIN32
    if (complete && _commit(_fileno(file))) complete = 0;
#else
    if (complete && fsync(fileno(file))) complete = 0;
#endif
    if (fclose(file)) complete = 0;
#ifdef _WIN32
    if (complete && MoveFileExA(temporary, path, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) return 0;
#else
    if (complete && !rename(temporary, path)) return 0;
#endif
    remove(temporary);
    return -1;
}
