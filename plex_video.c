// Plex Media Server client for the FruitBasket video app. GPL-3.0-or-later.
// JSON traversal adapted from the Plexify Plex client.
#if !defined(_WIN32) && !defined(_POSIX_C_SOURCE)
#define _POSIX_C_SOURCE 200809L
#endif
#include "plex_video.h"
#include "config.h"
#include "net.h"

#include <errno.h>
#include <limits.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define MAX_BODY (2u * 1024u * 1024u)
#define VIDEO_ROUTE "/video/:/transcode/universal/"

// Advertise the display's ceiling without requesting a fixed output frame rate.
static const char video_profile[] =
    "X-Plex-Client-Profile-Name: Generic\r\n"
    "X-Plex-Client-Profile-Extra: "
    "add-transcode-target(type=videoProfile&context=streaming&protocol=http"
    "&container=matroska&videoCodec=h264&audioCodec=aac&replace=true)"
    "+add-limitation(scope=videoCodec&scopeName=h264&type=upperBound"
    "&name=video.frameRate&value=30)\r\n";

static int numeric_id(const char *id) {
    if (!id || !*id) return 0;
    size_t n = 0;
    while (n < 39 && id[n] >= '0' && id[n] <= '9') ++n;
    return id[n] == '\0';
}

static int valid_base(const char *url) {
    const char *host = !strncmp(url, "https://", 8) ? url + 8 :
                       !strncmp(url, "http://", 7) ? url + 7 : NULL;
    if (!host || !*host || *host == '/' || *host == ':') return 0;
    for (const unsigned char *p = (const unsigned char *)host; *p; ++p) {
        if (*p <= 32 || *p >= 127 || *p == '@' || *p == '?' || *p == '#' || *p == '\\')
            return 0;
    }
    return 1;
}

static char *trim(char *s) {
    while (*s == ' ' || *s == '\t') ++s;
    size_t n = strlen(s);
    while (n && strchr(" \t\r\n", s[n - 1])) s[--n] = '\0';
    return s;
}

static int copy_value(char *out, size_t cap, const char *value) {
    size_t n = strlen(value);
    if (n >= cap) return -1;
    memcpy(out, value, n + 1);
    return 0;
}

int pv_config_read(const char *const paths[], struct pv_config *config) {
    if (!config) return PV_CONFIG;
    memset(config, 0, sizeof *config);
    FILE *file = NULL;
    for (size_t i = 0; paths[i]; ++i) {
        file = fopen(paths[i], "rb");
        if (file || errno != ENOENT) break;
    }
    if (!file) return PV_CONFIG;
    struct pv_config parsed = {0};
    char token[2048] = "", line[4096];
    int bad = 0;
    while (fgets(line, sizeof line, file)) {
        size_t len = strlen(line);
        if (len && line[len - 1] != '\n' && !feof(file)) {
            bad = 1;
            break;
        }
        char *key = trim(line);
        if (!*key || *key == '#') continue;
        char *equal = strchr(key, '=');
        if (!equal) { bad = 1; break; }
        *equal++ = '\0';
        key = trim(key);
        char *value = trim(equal);
        if (!strcmp(key, "url")) bad = copy_value(parsed.base, sizeof parsed.base, value);
        else if (!strcmp(key, "token") || !strcmp(key, "api_key"))
            bad = copy_value(token, sizeof token, value);
        if (bad) break;
    }
    bad |= !!ferror(file);
    fclose(file);
    if (bad || !valid_base(parsed.base) || !token[0]) return PV_CONFIG;
    size_t n = strlen(parsed.base);
    while (n && parsed.base[n - 1] == '/') parsed.base[--n] = '\0';
    for (const unsigned char *p = (const unsigned char *)token; *p; ++p)
        if (*p < 33 || *p > 126) return PV_CONFIG;

    int h = snprintf(parsed.headers, sizeof parsed.headers,
                     "X-Plex-Token: %s\r\n"
                     "X-Plex-Client-Identifier: fruitbasket-plex-video-ps5\r\n"
                     "X-Plex-Product: Netsix for FruitBasket\r\n"
                     "X-Plex-Version: 0.2.0\r\n"
                     "X-Plex-Platform: PS5\r\nX-Plex-Device: PS5\r\n",
                     token);
    if (h < 0 || (size_t)h >= sizeof parsed.headers) return PV_CONFIG;
    *config = parsed;
    return PV_OK;
}

// Bounded, strict JSON traversal. Values are slices of the response, never copied wholesale.
typedef struct { const char *p, *end; } value;
typedef struct { char *body; value container; } document;
static const char *ws(const char *p, const char *end) { while (p < end && (*p == ' ' || *p == '\n' || *p == '\r' || *p == '\t')) ++p; return p; }
static int hex(unsigned char c) { return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1; }
static const char *string_end(const char *p, const char *end) {
    if (p == end || *p++ != '"') return NULL;
    while (p < end) {
        unsigned char c = (unsigned char)*p++;
        if (c == '"') return p;
        if (c < 32) return NULL;
        if (c == '\\') {
            if (p == end) return NULL;
            char e = *p++;
            if (e == 'u') { for (int i = 0; i < 4; ++i) if (p == end || hex((unsigned char)*p++) < 0) return NULL; }
            else if (!e || !strchr("\"\\/bfnrt", e)) return NULL;
        }
    }
    return NULL;
}
static const char *skip_value(const char *p, const char *end, int depth) {
    p = ws(p, end); if (p == end || depth > 32) return NULL;
    if (*p == '"') return string_end(p, end);
    if (*p == '{' || *p == '[') {
        char close = *p == '{' ? '}' : ']'; int object = *p++ == '{';
        p = ws(p, end); if (p < end && *p == close) return p + 1;
        for (;;) {
            if (object) { p = string_end(p, end); if (!p) return NULL; p = ws(p, end); if (p == end || *p++ != ':') return NULL; }
            p = skip_value(p, end, depth + 1); if (!p) return NULL;
            p = ws(p, end); if (p == end) return NULL;
            if (*p == close) return p + 1;
            if (*p++ != ',') return NULL;
            p = ws(p, end);
        }
    }
    const char *q = p;
    while (q < end && *q != ',' && *q != ']' && *q != '}' && *q != ' ' && *q != '\n' && *q != '\r' && *q != '\t') ++q;
    size_t n = (size_t)(q - p);
    if ((n == 4 && (!memcmp(p, "true", 4) || !memcmp(p, "null", 4))) || (n == 5 && !memcmp(p, "false", 5))) return q;
    const char *r = p;
    if (r < q && *r == '-') ++r;
    if (r == q || *r < '0' || *r > '9') return NULL;
    if (*r == '0') ++r; else while (r < q && *r >= '0' && *r <= '9') ++r;
    if (r < q && *r == '.') { ++r; if (r == q || *r < '0' || *r > '9') return NULL; while (r < q && *r >= '0' && *r <= '9') ++r; }
    if (r < q && (*r == 'e' || *r == 'E')) { ++r; if (r < q && (*r == '+' || *r == '-')) ++r; if (r == q || *r < '0' || *r > '9') return NULL; while (r < q && *r >= '0' && *r <= '9') ++r; }
    return r == q ? q : NULL;
}
static unsigned u4(const char *p) { unsigned u = 0; for (int i = 0; i < 4; ++i) u = u * 16 + (unsigned)hex((unsigned char)p[i]); return u; }
static int text(value v, char *out, size_t cap) {
    if (!cap) return -1; out[0] = 0;
    if (!v.p || v.p == v.end || *v.p != '"') return -1;
    size_t n = 0; int truncated = 0; const char *p = v.p + 1;
    while (p < v.end - 1) {
        unsigned c = (unsigned char)*p++; char utf[4]; size_t k = 1;
        if (c == '\\') {
            char e = *p++;
            if (e == 'u') {
                c = u4(p); p += 4;
                if (c >= 0xD800 && c <= 0xDBFF && (size_t)(v.end - 1 - p) >= 6 && p[0] == '\\' && p[1] == 'u') {
                    unsigned lo = u4(p + 2);
                    if (lo >= 0xDC00 && lo <= 0xDFFF) { c = 0x10000 + ((c - 0xD800) << 10) + lo - 0xDC00; p += 6; }
                    else c = '?';
                } else if (c >= 0xD800 && c <= 0xDFFF) c = '?';
            } else c = (e == 'b' || e == 'f' || e == 'n' || e == 'r' || e == 't') ? ' ' : (unsigned char)e;
        } else if (c >= 0x80) {
            // Keep only complete, canonical UTF-8 sequences in display names.
            if (c < 0xC2 || c > 0xF4) return -1;
            k = c < 0xE0 ? 2 : c < 0xF0 ? 3 : 4; utf[0] = (char)c;
            if ((size_t)(v.end - 1 - p) < k - 1) return -1;
            unsigned char first = (unsigned char)*p;
            if ((c == 0xE0 && first < 0xA0) || (c == 0xED && first >= 0xA0) ||
                (c == 0xF0 && first < 0x90) || (c == 0xF4 && first >= 0x90)) return -1;
            for (size_t i = 1; i < k; ++i) {
                unsigned char t = (unsigned char)*p++;
                if ((t & 0xC0) != 0x80) return -1;
                utf[i] = (char)t;
            }
            if (n + k < cap && !truncated) { memcpy(out + n, utf, k); n += k; } else truncated = 1;
            continue;
        }
        if (c < 0x80) { utf[0] = c >= 32 ? (char)c : ' '; k = 1; }
        else if (c < 0x800) { utf[0] = (char)(0xC0 | c >> 6); utf[1] = (char)(0x80 | (c & 63)); k = 2; }
        else if (c < 0x10000) { utf[0] = (char)(0xE0 | c >> 12); utf[1] = (char)(0x80 | ((c >> 6) & 63)); utf[2] = (char)(0x80 | (c & 63)); k = 3; }
        else { utf[0] = (char)(0xF0 | c >> 18); utf[1] = (char)(0x80 | ((c >> 12) & 63)); utf[2] = (char)(0x80 | ((c >> 6) & 63)); utf[3] = (char)(0x80 | (c & 63)); k = 4; }
        if (n + k < cap && !truncated) { memcpy(out + n, utf, k); n += k; } else truncated = 1;
    }
    out[n] = 0; return truncated ? 1 : 0;
}
static value field(value object, const char *name) {
    value none = {0};
    if (!object.p || *object.p != '{') return none;
    const char *p = ws(object.p + 1, object.end);
    while (p < object.end && *p != '}') {
        const char *e = string_end(p, object.end); if (!e) return none;
        char key[64]; value k = {p, e}; int match = text(k, key, sizeof key) == 0 && !strcmp(key, name);
        p = ws(e, object.end); if (p == object.end || *p++ != ':') return none;
        p = ws(p, object.end); e = skip_value(p, object.end, 0); if (!e) return none;
        if (match) { value r = {p, e}; return r; }
        p = ws(e, object.end); if (p < object.end && *p == ',') p = ws(p + 1, object.end);
    }
    return none;
}
static int number(value v, long long *n) {
    if (!v.p || v.end <= v.p || v.end - v.p >= 32) return -1;
    char b[32]; memcpy(b, v.p, (size_t)(v.end - v.p)); b[v.end - v.p] = 0;
    for (char *p = b; *p; ++p) if (*p < '0' || *p > '9') return -1;
    errno = 0; char *e; long long k = strtoll(b, &e, 10);
    if (errno || *e) return -1; *n = k; return 0;
}
static int id_field(value obj, const char *key, char out[40]) {
    value v = field(obj, key); out[0] = 0;
    if (!v.p) return -1;
    if (*v.p == '"') { if (text(v, out, 40) != 0) return -1; }
    else { size_t n = (size_t)(v.end - v.p); if (n >= 40) return -1; memcpy(out, v.p, n); out[n] = 0; }
    return numeric_id(out) ? 0 : -1;
}
static int string_field(value obj, const char *key, char *out, size_t n) { return text(field(obj, key), out, n); }
// On first call cursor must be NULL. 1 item, 0 end, -1 wrong shape.
static int next(value array, const char **cursor, value *out) {
    if (!array.p || *array.p != '[') return -1;
    const char *p = *cursor ? *cursor : array.p + 1;
    p = ws(p, array.end); if (p < array.end && *p == ',') p = ws(p + 1, array.end);
    if (p == array.end || *p == ']') return 0;
    const char *e = skip_value(p, array.end, 0); if (!e) return -1;
    out->p = p; out->end = e; *cursor = e; return 1;
}

static int response_error(int status) {
    if (status == 401 || status == 403) return PV_AUTH;
    if (status == NET_ESETUP || status == NET_ECONNECT || status == 408 ||
        status == 429 || status >= 500) return PV_OFFLINE;
    return PV_RESPONSE;
}

static int get_document(const char *url, const char *request_headers, document *doc) {
    char headers[4096];
    int h = snprintf(headers, sizeof headers, "%sAccept: application/json\r\n", request_headers);
    if (h < 0 || (size_t)h >= sizeof headers) return PV_CONFIG;
    uint8_t *body = NULL;
    size_t length = 0;
    int status = net_get(url, headers, &body, &length, MAX_BODY, NULL);
    if (status || !body || !length) {
        free(body);
        return response_error(status);
    }
    const char *end = (const char *)body + length;
    const char *start = ws((const char *)body, end);
    const char *close = skip_value(start, end, 0);
    if (!close || ws(close, end) != end) {
        free(body);
        return PV_RESPONSE;
    }
    value container = field((value){start, close}, "MediaContainer");
    if (!container.p || *container.p != '{') {
        free(body);
        return PV_RESPONSE;
    }
    *doc = (document){ .body = (char *)body, .container = container };
    return PV_OK;
}

int pv_usable_config(const struct pv_config *config) {
    return config && memchr(config->base, 0, sizeof config->base) &&
           memchr(config->headers, 0, sizeof config->headers) &&
           config->headers[0] && valid_base(config->base);
}

int pv_video_libraries(const struct pv_config *config, int offset, struct pv_page *page) {
    if (!page) return PV_RESPONSE;
    *page = (struct pv_page){0};
    if (offset < 0) return PV_RESPONSE;
    if (!pv_usable_config(config)) return PV_CONFIG;

    char url[512];
    int n = snprintf(url, sizeof url, "%s/library/sections", config->base);
    if (n < 0 || (size_t)n >= sizeof url) return PV_CONFIG;
    document doc;
    int error = get_document(url, config->headers, &doc);
    if (error) return error;

    struct pv_page result = {0};
    value array = field(doc.container, "Directory"), row;
    const char *cursor = NULL;
    int step = 0;
    if (array.p) while ((step = next(array, &cursor, &row)) > 0) {
        char type[24];
        if (string_field(row, "type", type, sizeof type)) continue;
        struct pv_item item = {0};
        if (!strcmp(type, "movie")) item.kind = PV_MOVIE;
        else if (!strcmp(type, "show")) item.kind = PV_SHOW;
        else continue;
        if (id_field(row, "key", item.id) && id_field(row, "id", item.id)) { step = -1; break; }
        if (string_field(row, "title", item.title, sizeof item.title) < 0 || !item.title[0])
            snprintf(item.title, sizeof item.title, "%s", item.kind == PV_MOVIE ? "Movies" : "TV Shows");
        if (result.total >= offset && result.count < PV_PAGE_SIZE) result.items[result.count++] = item;
        ++result.total;
    }
    free(doc.body);
    if (step < 0) return PV_RESPONSE;
    *page = result;
    return PV_OK;
}

static int page_number(value v, long long *out) {
    // Older Plex responses can serialize container counts as strings.
    if (v.p && *v.p == '"') v = (value){v.p + 1, v.end - 1};
    return number(v, out);
}

static void fallback_title(struct pv_item *item, value row, const char *type) {
    long long index;
    if ((item->kind == PV_SEASON || item->kind == PV_EPISODE) &&
        !page_number(field(row, "index"), &index)) {
        if (item->kind == PV_SEASON && index == 0)
            snprintf(item->title, sizeof item->title, "Specials");
        else
            snprintf(item->title, sizeof item->title, "%s %lld",
                     item->kind == PV_SEASON ? "Season" : "Episode", index);
    } else {
        snprintf(item->title, sizeof item->title, "Untitled %s", type);
    }
}

static int read_item(value row, enum pv_item_kind kind, struct pv_item *item) {
    static const char *const types[] = {"movie", "show", "season", "episode"};
    char type[24];
    *item = (struct pv_item){.kind = kind};
    if (id_field(row, "ratingKey", item->id) || string_field(row, "type", type, sizeof type) ||
        strcmp(type, types[kind])) return PV_RESPONSE;
    if (string_field(row, "title", item->title, sizeof item->title) < 0 || !item->title[0])
        fallback_title(item, row, types[kind]);
    if (kind == PV_MOVIE || kind == PV_EPISODE) {
        long long duration, progress, history;
        if (!page_number(field(row, "duration"), &duration)) item->duration_ms = duration;
        if (!page_number(field(row, "viewOffset"), &progress)) {
            item->has_watch_state = 1;
            if (progress / 1000 <= INT_MAX && (!item->duration_ms || progress < item->duration_ms))
                item->resume_seconds = (int)(progress / 1000);
        } else if ((!page_number(field(row, "lastViewedAt"), &history) && history > 0) ||
                   (!page_number(field(row, "viewCount"), &history) && history > 0)) {
            item->has_watch_state = 1;
        }
    }
    return PV_OK;
}

static int playable_kind(value row, enum pv_item_kind *kind) {
    char type[24];
    if (string_field(row, "type", type, sizeof type)) return -1;
    if (!strcmp(type, "movie")) *kind = PV_MOVIE;
    else if (!strcmp(type, "episode")) *kind = PV_EPISODE;
    else return 1;
    return 0;
}

static int read_metadata_page(value container, enum pv_item_kind kind, int offset, struct pv_page *page) {
    value from = field(container, "offset");
    long long start = 0;
    if (from.p && (page_number(from, &start) || start != offset)) return PV_RESPONSE;

    struct pv_page result = {0};
    value array = field(container, "Metadata"), row;
    const char *cursor = NULL;
    int step = 0, received = 0;
    if (array.p) while ((step = next(array, &cursor, &row)) > 0) {
        struct pv_item item;
        if (read_item(row, kind, &item)) return PV_RESPONSE;
        if (start + received >= offset && result.count < PV_PAGE_SIZE) result.items[result.count++] = item;
        ++received;
    }
    if (step < 0) return PV_RESPONSE;

    value size = field(container, "size");
    long long count;
    if (size.p && (page_number(size, &count) || count != received)) return PV_RESPONSE;
    value total = field(container, "totalSize");
    long long length = start + received;
    if (total.p) {
        if (page_number(total, &length) || length > INT_MAX) return PV_RESPONSE;
        if ((received && start + received > length) || (!received && offset < length))
            return PV_RESPONSE;
        // A server that omits offset can return a full list, or a stale first page.
        if (!from.p && offset && received && received != length) return PV_RESPONSE;
    } else if (from.p && received >= PV_PAGE_SIZE) {
        ++length;
    }
    if (length > INT_MAX) return PV_RESPONSE;
    result.total = (int)length;
    *page = result;
    return PV_OK;
}

static int fetch_metadata_page(const char *url, const char *headers, enum pv_item_kind kind,
                               int offset, struct pv_page *page) {
    document doc;
    int error = get_document(url, headers, &doc);
    if (error) return error;
    error = read_metadata_page(doc.container, kind, offset, page);
    free(doc.body);
    return error;
}

int pv_library_items(const struct pv_config *config, const char *library_id, enum pv_item_kind kind,
                     int offset, struct pv_page *page) {
    if (!page) return PV_RESPONSE;
    *page = (struct pv_page){0};
    if (!numeric_id(library_id) || offset < 0 || (kind != PV_MOVIE && kind != PV_SHOW))
        return PV_RESPONSE;
    if (!pv_usable_config(config)) return PV_CONFIG;

    char url[640];
    int n = snprintf(url, sizeof url, "%s/library/sections/%s/all?type=%d"
                     "&X-Plex-Container-Start=%d&X-Plex-Container-Size=%d",
                     config->base, library_id, kind == PV_MOVIE ? 1 : 2, offset, PV_PAGE_SIZE);
    if (n < 0 || (size_t)n >= sizeof url) return PV_CONFIG;
    return fetch_metadata_page(url, config->headers, kind, offset, page);
}

int pv_children(const struct pv_config *config, const char *parent_id, enum pv_item_kind kind,
                int offset, struct pv_page *page) {
    if (!page) return PV_RESPONSE;
    *page = (struct pv_page){0};
    if (!numeric_id(parent_id) || offset < 0 || (kind != PV_SEASON && kind != PV_EPISODE))
        return PV_RESPONSE;
    if (!pv_usable_config(config)) return PV_CONFIG;

    char url[512], headers[sizeof config->headers];
    int n = snprintf(url, sizeof url, "%s/library/metadata/%s/children%s",
                     config->base, parent_id, kind == PV_SEASON ? "?excludeAllLeaves=1" : "");
    int h = snprintf(headers, sizeof headers, "%sX-Plex-Container-Start: %d\r\n"
                     "X-Plex-Container-Size: %d\r\n", config->headers, offset, PV_PAGE_SIZE);
    if (n < 0 || (size_t)n >= sizeof url || h < 0 || (size_t)h >= sizeof headers)
        return PV_CONFIG;
    return fetch_metadata_page(url, headers, kind, offset, page);
}

static void related_id(value row, const char *id_field_name, const char *key_field_name, char id[40]) {
    if (!id_field(row, id_field_name, id)) return;
    id[0] = '\0';
    static const char prefix[] = "/library/metadata/";
    char key[80];
    if (string_field(row, key_field_name, key, sizeof key) ||
        strncmp(key, prefix, sizeof prefix - 1)) return;
    const char *digits = key + sizeof prefix - 1;
    size_t n = strspn(digits, "0123456789");
    if (n && n < 40 && (!digits[n] || !strcmp(digits + n, "/children"))) {
        memcpy(id, digits, n);
        id[n] = '\0';
    }
}

static void watch_episode_position(value row, struct pv_episode_position *position) {
    position->season_index = position->episode_index = -1;
    position->season.kind = PV_SEASON;
    related_id(row, "grandparentRatingKey", "grandparentKey", position->show_id);
    related_id(row, "parentRatingKey", "parentKey", position->season.id);
    string_field(row, "grandparentTitle", position->show_title, sizeof position->show_title);
    if (string_field(row, "parentTitle", position->season.title, sizeof position->season.title) < 0 ||
        !position->season.title[0]) {
        long long season;
        if (!page_number(field(row, "parentIndex"), &season))
            snprintf(position->season.title, sizeof position->season.title, "Season %lld", season);
    }
}

static int read_watch_page(value container, int offset, int grouped_count,
                           struct pv_watch_page *page) {
    struct pv_watch_page result = {0};
    value from = field(container, "offset");
    long long start = 0;
    if (from.p && (page_number(from, &start) || (start && start != offset))) return PV_RESPONSE;
    value array = field(container, "Metadata"), size = field(container, "size"), row;
    long long declared_size = 0;
    if (size.p && page_number(size, &declared_size)) return PV_RESPONSE;
    if (!array.p && (!size.p || declared_size)) return PV_RESPONSE;

    const char *cursor = NULL;
    int step = 0, received = 0, playable = 0;
    if (array.p) while ((step = next(array, &cursor, &row)) > 0) {
        int raw_row = received++;
        enum pv_item_kind kind;
        int type = playable_kind(row, &kind);
        if (type > 0) continue;
        struct pv_item item;
        if (type < 0 || read_item(row, kind, &item)) return PV_RESPONSE;
        int selected_row = from.p && !grouped_count ? raw_row : playable;
        ++playable;
        if (start + selected_row < offset || result.page.count == PV_PAGE_SIZE) continue;
        int slot = result.page.count++;
        item.has_watch_state = 1;
        result.page.items[slot] = item;
        if (kind == PV_EPISODE) watch_episode_position(row, &result.positions[slot]);
    }
    if (step < 0 || (size.p && declared_size != received)) return PV_RESPONSE;

    value total = field(container, "totalSize");
    long long length = start + received;
    if (total.p && (page_number(total, &length) || (received && length < start + received)))
        return PV_RESPONSE;
    // The items endpoint can page server-side. The hub returns a prefix to slice locally.
    if (!start && offset && !grouped_count && received &&
        (received <= PV_PAGE_SIZE || (total.p && length != received))) return PV_RESPONSE;
    if ((!from.p || grouped_count) && length == received) length = playable;
    value more = field(container, "more");
    int has_more = more.p && more.end - more.p == 4 && !memcmp(more.p, "true", 4);
    if (!total.p && received &&
        (has_more || (grouped_count ? received >= grouped_count : from.p && received >= PV_PAGE_SIZE)))
        ++length;
    if (length > INT_MAX) return PV_RESPONSE;
    result.page.total = (int)length;
    *page = result;
    return PV_OK;
}

static int is_continue_hub(value hub) {
    char name[64];
    if (!string_field(hub, "hubIdentifier", name, sizeof name) &&
        (!strcmp(name, "home.continue") || !strcmp(name, "home.continueWatching"))) return 1;
    return !string_field(hub, "key", name, sizeof name) &&
           (!strcmp(name, "/hubs/home/continueWatching") || !strcmp(name, "/hubs/continueWatching/items"));
}

static int read_continue_document(value container, int offset, int grouped_count,
                                  struct pv_watch_page *page) {
    value hubs = field(container, "Hub"), hub;
    if (!hubs.p || field(container, "Metadata").p)
        return read_watch_page(container, offset, grouped_count, page);
    const char *cursor = NULL;
    int step;
    while ((step = next(hubs, &cursor, &hub)) > 0) {
        if (is_continue_hub(hub)) return read_watch_page(hub, offset, grouped_count, page);
    }
    // Plex can omit the entire Continue Watching hub when it has no items.
    return step < 0 ? PV_RESPONSE : PV_OK;
}

int pv_plex_continue(const struct pv_config *config, int offset, struct pv_watch_page *page) {
    if (!page) return PV_RESPONSE;
    *page = (struct pv_watch_page){0};
    if (offset < 0 || offset > INT_MAX - PV_PAGE_SIZE - 1) return PV_RESPONSE;
    if (!pv_usable_config(config)) return PV_CONFIG;

    char url[512], headers[sizeof config->headers];
    int n = snprintf(url, sizeof url, "%s/hubs/continueWatching/items", config->base);
    int h = snprintf(headers, sizeof headers, "%sX-Plex-Container-Start: %d\r\n"
                     "X-Plex-Container-Size: %d\r\n", config->headers, offset, PV_PAGE_SIZE);
    if (n < 0 || (size_t)n >= sizeof url || h < 0 || (size_t)h >= sizeof headers) return PV_CONFIG;
    document doc;
    int error = get_document(url, headers, &doc);
    if (!error) {
        error = read_continue_document(doc.container, offset, 0, page);
        free(doc.body);
    }
    if (error != PV_RESPONSE) return error;

    int count = offset + PV_PAGE_SIZE + 1;
    n = snprintf(url, sizeof url, "%s/hubs/continueWatching?count=%d", config->base, count);
    if (n < 0 || (size_t)n >= sizeof url) return PV_CONFIG;
    error = get_document(url, config->headers, &doc);
    if (!error) {
        error = read_continue_document(doc.container, offset, count, page);
        free(doc.body);
    }
    return error;
}

int pv_plex_watch_item(const struct pv_config *config, const char *id, struct pv_item *item) {
    if (!item) return PV_RESPONSE;
    *item = (struct pv_item){0};
    if (!numeric_id(id)) return PV_RESPONSE;
    if (!pv_usable_config(config)) return PV_CONFIG;
    char url[512];
    int n = snprintf(url, sizeof url, "%s/library/metadata/%s", config->base, id);
    if (n < 0 || (size_t)n >= sizeof url) return PV_CONFIG;
    document doc;
    int error = get_document(url, config->headers, &doc);
    if (error) return error;
    const char *cursor = NULL;
    value array = field(doc.container, "Metadata"), row;
    enum pv_item_kind kind;
    struct pv_item found;
    if (next(array, &cursor, &row) != 1 || playable_kind(row, &kind) ||
        read_item(row, kind, &found) || strcmp(found.id, id) || next(array, &cursor, &row))
        error = PV_RESPONSE;
    else
        *item = found;
    free(doc.body);
    return error;
}

static int pv_page_start(int index) {
    return index - index % PV_PAGE_SIZE;
}

static int locate_child(const struct pv_config *config, const char *parent, enum pv_item_kind kind,
                        const char *id, int *index, struct pv_page *page) {
    if (*index >= 0) {
        int offset = pv_page_start(*index), row = *index - offset;
        int error = pv_children(config, parent, kind, offset, page);
        if (error) return error;
        return row < page->count && !strcmp(page->items[row].id, id) ? PV_OK : PV_RESPONSE;
    }
    char previous[40] = "";
    for (int offset = 0; ; offset += PV_PAGE_SIZE) {
        int error = pv_children(config, parent, kind, offset, page);
        if (error) return error;
        if (!page->count || !strcmp(previous, page->items[0].id)) return PV_RESPONSE;
        for (int row = 0; row < page->count; ++row) {
            if (!strcmp(page->items[row].id, id)) {
                *index = offset + row;
                return PV_OK;
            }
        }
        if (page->count != PV_PAGE_SIZE || page->total - offset <= page->count)
            return PV_RESPONSE;
        memcpy(previous, page->items[0].id, sizeof previous);
    }
}

static int next_season_episode(const struct pv_config *config, const struct pv_item *current_episode,
                               struct pv_episode_next *candidate) {
    struct pv_episode_position *position = &candidate->position;
    struct pv_page seasons;
    int status = locate_child(config, position->show_id, PV_SEASON, position->season.id,
                              &position->season_index, &seasons);
    if (status) return status;
    int offset = pv_page_start(position->season_index);
    int row = position->season_index - offset;

    for (++row; ; row = 0) {
        for (; row < seasons.count; ++row) {
            const struct pv_item *season = &seasons.items[row];
            if (!strcmp(season->id, position->season.id)) return PV_RESPONSE;
            status = pv_children(config, season->id, PV_EPISODE, 0, &candidate->page);
            if (status) return status;
            if (!candidate->page.count) continue;
            if (!strcmp(candidate->page.items[0].id, current_episode->id)) return PV_RESPONSE;
            position->season = *season;
            position->season_index = offset + row;
            position->episode_index = 0;
            candidate->episode = candidate->page.items[0];
            return PV_OK;
        }
        if (seasons.total - offset <= seasons.count) return PV_OK;
        if (seasons.count != PV_PAGE_SIZE) return PV_RESPONSE;
        offset += PV_PAGE_SIZE;
        status = pv_children(config, position->show_id, PV_SEASON, offset, &seasons);
        if (status) return status;
    }
}

int pv_next_episode(const struct pv_config *config, const struct pv_episode_position *current,
                    const struct pv_item *current_episode, struct pv_episode_next *next) {
    if (!next) return PV_RESPONSE;
    *next = (struct pv_episode_next){0};
    if (!current || !current_episode || current->season_index < -1 || current->episode_index < -1 ||
        current->season.kind != PV_SEASON || current_episode->kind != PV_EPISODE ||
        !numeric_id(current->show_id) || !numeric_id(current->season.id) || !numeric_id(current_episode->id))
        return PV_RESPONSE;

    struct pv_episode_next candidate = {.position = *current};
    int status = locate_child(config, current->season.id, PV_EPISODE, current_episode->id,
                              &candidate.position.episode_index, &candidate.page);
    if (status) return status;
    int offset = pv_page_start(candidate.position.episode_index);
    int index = candidate.position.episode_index + 1;
    if (index < candidate.page.total) {
        int next_offset = pv_page_start(index);
        if (next_offset != offset) {
            status = pv_children(config, current->season.id, PV_EPISODE, next_offset, &candidate.page);
            if (status) return status;
        }
        // A full page without a reported total can be followed by an empty one.
        if (index < candidate.page.total) {
            int row = index - next_offset;
            if (row >= candidate.page.count || !strcmp(candidate.page.items[row].id, current_episode->id))
                return PV_RESPONSE;
            if (candidate.position.season_index < 0) {
                struct pv_page seasons;
                status = locate_child(config, current->show_id, PV_SEASON, current->season.id,
                                      &candidate.position.season_index, &seasons);
                if (status) return status;
            }
            candidate.position.episode_index = index;
            candidate.episode = candidate.page.items[row];
            *next = candidate;
            return PV_OK;
        }
    }
    status = next_season_episode(config, current_episode, &candidate);
    if (!status && candidate.episode.id[0]) *next = candidate;
    return status;
}

static void make_session_id(char out[40]) {
    static atomic_uint counter;
    unsigned sequence = atomic_fetch_add_explicit(&counter, 1, memory_order_relaxed);
    struct timespec now = {0};
#ifdef _WIN32
    timespec_get(&now, TIME_UTC);
#else
    clock_gettime(CLOCK_REALTIME, &now);
#endif
    unsigned seconds = (unsigned)now.tv_sec, nanos = (unsigned)now.tv_nsec;
    snprintf(out, 40, "%08x-%04x-4%03x-8%03x-%08x%04x", seconds,
             nanos >> 16, nanos & 0xfffu, sequence & 0xfffu,
             sequence, nanos & 0xffffu);
}

int pv_video_prepare_quality(const struct pv_config *config, const char *video_id, int seconds,
                             enum pv_quality quality, struct pv_video_request *request) {
    static const struct {
        unsigned width, height, bitrate;
    } profiles[] = {
        [PV_QUALITY_STANDARD] = {320, 180, 600},
        [PV_QUALITY_HIGH] = {640, 360, 2000},
    };
    if (!request) return PV_RESPONSE;
    memset(request, 0, sizeof *request);
    if (!pv_usable_config(config)) return PV_CONFIG;
    if (!numeric_id(video_id) || seconds < 0 || (unsigned)quality >= sizeof profiles / sizeof profiles[0])
        return PV_RESPONSE;
    const unsigned bitrate = profiles[quality].bitrate;

    struct pv_video_request candidate = {0};
    make_session_id(candidate.session);
    int h = snprintf(candidate.headers, sizeof candidate.headers,
                     "%s%sX-Plex-Session-Identifier: %s\r\n",
                     config->headers, video_profile, candidate.session);
    if (h < 0 || (size_t)h >= sizeof candidate.headers) return PV_CONFIG;

    char args[640];
    int a = snprintf(args, sizeof args,
                     "?path=%%2Flibrary%%2Fmetadata%%2F%s&protocol=http"
                     "&directPlay=0&directStream=0&directStreamAudio=0&location=lan"
                     "&mediaIndex=0&partIndex=0&subtitles=none&audioChannelCount=2"
                     "&videoResolution=%ux%u&videoBitrate=%u&maxVideoBitrate=%u"
                     "&offset=%d&transcodeSessionId=%s&session=%s",
                     video_id, profiles[quality].width, profiles[quality].height, bitrate, bitrate,
                     seconds, candidate.session, candidate.session);
    if (a < 0 || (size_t)a >= sizeof args) return PV_CONFIG;
    char decision[sizeof candidate.url];
    int d = snprintf(decision, sizeof decision, "%s" VIDEO_ROUTE "decision%s", config->base, args);
    int s = snprintf(candidate.url, sizeof candidate.url, "%s" VIDEO_ROUTE "start.mkv%s", config->base, args);
    int stop = snprintf(candidate.stop_url, sizeof candidate.stop_url,
                        "%s" VIDEO_ROUTE "stop?session=%s", config->base, candidate.session);
    if (d < 0 || (size_t)d >= sizeof decision || s < 0 || (size_t)s >= sizeof candidate.url ||
        stop < 0 || (size_t)stop >= sizeof candidate.stop_url) return PV_CONFIG;

    document doc;
    int rc = get_document(decision, candidate.headers, &doc);
    if (rc) return rc;
    value decision_code = field(doc.container, "transcodeDecisionCode");
    value general_code = field(doc.container, "generalDecisionCode");
    long long code;
    rc = number(decision_code.p ? decision_code : general_code, &code) ? PV_RESPONSE :
         (code == 1000 || code == 1001) ? PV_OK : PV_TRANSCODE;
    free(doc.body);
    if (rc) return rc;
    *request = candidate;
    return PV_OK;
}

int pv_video_prepare_at(const struct pv_config *config, const char *video_id, int seconds,
                        struct pv_video_request *request) {
    return pv_video_prepare_quality(config, video_id, seconds, PV_QUALITY_STANDARD, request);
}

int pv_video_prepare(const struct pv_config *config, const char *video_id,
                     struct pv_video_request *request) {
    return pv_video_prepare_at(config, video_id, 0, request);
}

void pv_video_stop_session(const struct pv_video_request *request) {
    if (!request || !request->stop_url[0]) return;
    net_stream *stream = NULL;
    if (!net_open(request->stop_url, request->headers, &stream)) net_close(stream);
}

const char *pv_error_text(int error) {
    switch (error) {
    case PV_OK: return "";
    case PV_CONFIG: return "Set up Plex in " PLEX_CONFIG_APP;
    case PV_AUTH: return "Plex refused access. Check your Plex token.";
    case PV_OFFLINE: return "Plex could not be reached";
    case PV_TRANSCODE: return "Plex could not convert this video";
    default: return "Unexpected response from Plex";
    }
}
