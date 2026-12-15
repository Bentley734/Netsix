// Copyright (C) 2026. GPL-3.0-or-later.
// Mocked PMS responses, configured origin, and a synthetic token only.
#include "plex_video.h"
#include "net.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char origin[] = "http://plex.test:32400";
static const char credential[] = "X-Plex-Token: TEST_FIXTURE_ONLY\r\n";
static const char *mock_body;
static int mock_status, calls, stop_calls;
static char last_url[2048], last_headers[4096];

struct expected_request {
    const char *path;
    int offset;
    const char *body;
    int status;
};

static const struct expected_request *expected_requests;
static size_t expected_count, expected_at;

int net_get(const char *url, const char *headers, uint8_t **out, size_t *size,
            size_t limit, volatile uint32_t *got) {
    (void)got;
    assert(!strncmp(url, origin, sizeof origin - 1) && url[sizeof origin - 1] == '/');
    assert(!strstr(url, "TEST_FIXTURE_ONLY") && strstr(headers, credential));
    assert(strstr(headers, "Accept: application/json\r\n"));
    assert(strlen(url) < sizeof last_url && strlen(headers) < sizeof last_headers);
    strcpy(last_url, url);
    strcpy(last_headers, headers);
    ++calls;
    *out = NULL;
    *size = 0;
    int status = mock_status;
    const char *body = mock_body;
    if (expected_requests) {
        assert(expected_at < expected_count);
        const struct expected_request *expected = &expected_requests[expected_at++];
        char paging[80];
        snprintf(paging, sizeof paging, "X-Plex-Container-Start: %d\r\nX-Plex-Container-Size: 4\r\n",
                 expected->offset);
        assert(!strcmp(url + sizeof origin - 1, expected->path));
        if (expected->offset >= 0) assert(strstr(headers, paging));
        status = expected->status;
        body = expected->body;
    }
    if (status) return status;
    *size = strlen(body);
    assert(*size <= limit);
    *out = malloc(*size + 1);
    assert(*out);
    memcpy(*out, body, *size + 1);
    return 0;
}

struct net_stream { int mock; };
static struct net_stream stopped;

int net_open(const char *url, const char *headers, net_stream **stream) {
    assert(!strncmp(url, origin, sizeof origin - 1) && url[sizeof origin - 1] == '/');
    assert(strstr(url, "/video/:/transcode/universal/stop?session="));
    assert(!strstr(url, "TEST_FIXTURE_ONLY") && strstr(headers, credential));
    ++stop_calls;
    *stream = &stopped;
    return 0;
}

void net_close(net_stream *stream) { assert(stream == &stopped); }

static void write_fixture(const char *file, const char *contents) {
    FILE *f = fopen(file, "wb");
    assert(f);
    assert(fwrite(contents, 1, strlen(contents), f) == strlen(contents));
    assert(!fclose(f));
}

static int check_next(const struct pv_config *config, const struct pv_episode_position *position,
                      const struct pv_item *episode, struct pv_episode_next *next,
                      const struct expected_request *requests, size_t count) {
    expected_requests = requests;
    expected_count = count;
    expected_at = 0;
    int result = pv_next_episode(config, position, episode, next);
    assert(expected_at == count);
    expected_requests = NULL;
    return result;
}

static void test_next_episode(const struct pv_config *config) {
    static const char show_children[] = "/library/metadata/200/children?excludeAllLeaves=1";
    static const char current_season[] = "/library/metadata/205/children";
    static const char next_season[] = "/library/metadata/207/children";
    static const char first_episode_page[] =
        "{\"MediaContainer\":{\"offset\":0,\"size\":4,\"totalSize\":5,\"Metadata\":["
        "{\"ratingKey\":301,\"type\":\"episode\",\"title\":\"Episode 1\"},"
        "{\"ratingKey\":302,\"type\":\"episode\",\"title\":\"Episode 2\"},"
        "{\"ratingKey\":303,\"type\":\"episode\",\"title\":\"Episode 3\"},"
        "{\"ratingKey\":304,\"type\":\"episode\",\"title\":\"Episode 4\"}]}}";
    static const char last_episode_page[] =
        "{\"MediaContainer\":{\"offset\":4,\"size\":1,\"totalSize\":5,\"Metadata\":["
        "{\"ratingKey\":305,\"type\":\"episode\",\"title\":\"Finale\"}]}}";
    static const char first_season_page[] =
        "{\"MediaContainer\":{\"offset\":0,\"size\":4,\"totalSize\":6,\"Metadata\":["
        "{\"ratingKey\":202,\"type\":\"season\",\"index\":1},"
        "{\"ratingKey\":203,\"type\":\"season\",\"index\":2},"
        "{\"ratingKey\":204,\"type\":\"season\",\"index\":3},"
        "{\"ratingKey\":205,\"type\":\"season\",\"index\":4}]}}";
    static const char last_season_page[] =
        "{\"MediaContainer\":{\"offset\":4,\"size\":2,\"totalSize\":6,\"Metadata\":["
        "{\"ratingKey\":206,\"type\":\"season\",\"index\":5},"
        "{\"ratingKey\":207,\"type\":\"season\",\"index\":6}]}}";
    static const char first_later_episode[] =
        "{\"MediaContainer\":{\"size\":1,\"totalSize\":1,\"Metadata\":["
        "{\"ratingKey\":401,\"type\":\"episode\",\"title\":\"New season\"}]}}";
    static const struct expected_request same_page[] = {
        {current_season, 0, first_episode_page, 0},
    };
    static const struct expected_request next_page[] = {
        {current_season, 0, first_episode_page, 0}, {current_season, 4, last_episode_page, 0},
    };
    static const struct expected_request later_season[] = {
        {current_season, 4, last_episode_page, 0},
        {show_children, 0, first_season_page, 0}, {show_children, 4, last_season_page, 0},
        {"/library/metadata/206/children", 0, "{\"MediaContainer\":{\"size\":0}}", 0},
        {next_season, 0, first_later_episode, 0},
    };
    static const struct expected_request show_end[] = {
        {next_season, 0, first_later_episode, 0}, {show_children, 4, last_season_page, 0},
    };
    static const struct expected_request offline[] = {
        {current_season, 0, first_episode_page, 0}, {current_season, 4, NULL, NET_ECONNECT},
    };

    struct pv_episode_position position = {
        .show_id = "200", .season = {.id = "205", .title = "Season 4", .kind = PV_SEASON},
        .season_index = 3, .episode_index = 1,
    };
    struct pv_item episode = {.id = "302", .kind = PV_EPISODE};
    struct pv_episode_next next;
    assert(check_next(config, &position, &episode, &next, same_page, 1) == PV_OK);
    assert(!strcmp(next.episode.id, "303") && next.position.episode_index == 2);
    assert(next.position.season_index == 3 && !strcmp(next.position.season.id, "205"));
    assert(next.page.count == 4 && next.page.total == 5);

    position.episode_index = 3;
    strcpy(episode.id, "304");
    assert(check_next(config, &position, &episode, &next, next_page, 2) == PV_OK);
    assert(!strcmp(next.episode.id, "305") && next.position.episode_index == 4);
    assert(next.page.count == 1 && !strcmp(next.page.items[0].id, "305"));
    assert(check_next(config, &position, &episode, &next, offline, 2) == PV_OFFLINE);
    assert(!next.episode.id[0]);

    position.episode_index = 4;
    strcpy(episode.id, "305");
    assert(check_next(config, &position, &episode, &next, later_season, 5) == PV_OK);
    assert(!strcmp(next.episode.id, "401") && next.position.episode_index == 0);
    assert(next.position.season_index == 5 && !strcmp(next.position.season.id, "207"));
    assert(!strcmp(next.position.season.title, "Season 6") && !strcmp(next.position.show_id, "200"));
    position = next.position;
    episode = next.episode;
    assert(check_next(config, &position, &episode, &next, show_end, 2) == PV_OK && !next.episode.id[0]);

    // A stale position must never pick the successor of a different episode.
    strcpy(episode.id, "999");
    assert(check_next(config, &position, &episode, &next, show_end, 1) == PV_RESPONSE && !next.episode.id[0]);

    // The hub supplies season/episode numbers, which are not their row offsets.
    static const struct expected_request hub_episode[] = {
        {current_season, 0, first_episode_page, 0},
        {current_season, 4, last_episode_page, 0},
        {show_children, 0, first_season_page, 0},
    };
    position.season_index = position.episode_index = -1;
    strcpy(position.season.id, "205");
    strcpy(episode.id, "304");
    assert(check_next(config, &position, &episode, &next, hub_episode, 3) == PV_OK);
    assert(!strcmp(next.episode.id, "305") && next.position.episode_index == 4);
    assert(next.position.season_index == 3);
}

static int check_continue(const struct pv_config *config, int offset, struct pv_watch_page *page,
                          const struct expected_request *requests, size_t count) {
    expected_requests = requests;
    expected_count = count;
    expected_at = 0;
    int result = pv_plex_continue(config, offset, page);
    assert(expected_at == count);
    expected_requests = NULL;
    return result;
}

static void test_watch_state(const struct pv_config *config) {
    static const char items_path[] = "/hubs/continueWatching/items";
    static const char later_page[] =
        "{\"MediaContainer\":{\"offset\":4,\"size\":3,\"totalSize\":7,\"Metadata\":["
        "{\"ratingKey\":300,\"type\":\"episode\",\"title\":\"Unstarted episode\","
        "\"grandparentKey\":\"/library/metadata/200\",\"grandparentTitle\":\"A show\","
        "\"parentKey\":\"/library/metadata/205/children\",\"parentIndex\":4,\"index\":12,\"duration\":300000},"
        "{\"ratingKey\":400,\"type\":\"track\",\"title\":\"Unsupported item\"},"
        "{\"ratingKey\":500,\"type\":\"movie\",\"title\":\"Partial movie\","
        "\"viewOffset\":\"29855\",\"duration\":\"1000000\"}]}}";
    static const struct expected_request paged_items[] = {{items_path, 4, later_page, 0}};
    struct pv_watch_page page;
    assert(check_continue(config, 4, &page, paged_items, 1) == PV_OK);
    assert(page.page.total == 7 && page.page.count == 2);
    assert(!strcmp(page.page.items[0].id, "300") && page.page.items[0].kind == PV_EPISODE);
    assert(page.page.items[0].has_watch_state && !page.page.items[0].resume_seconds);
    assert(!strcmp(page.positions[0].show_id, "200") && !strcmp(page.positions[0].show_title, "A show"));
    assert(!strcmp(page.positions[0].season.id, "205") && !strcmp(page.positions[0].season.title, "Season 4"));
    assert(page.positions[0].season_index == -1 && page.positions[0].episode_index == -1);
    assert(page.page.items[1].resume_seconds == 29 && page.page.items[1].duration_ms == 1000000);

    static const struct expected_request empty[] = {
        {items_path, 0, "{\"MediaContainer\":{\"size\":0}}", 0},
    };
    assert(check_continue(config, 0, &page, empty, 1) == PV_OK && !page.page.total && !page.page.count);
    static const struct expected_request unauthorized[] = {{items_path, 0, NULL, 401}};
    assert(check_continue(config, 0, &page, unauthorized, 1) == PV_AUTH && !page.page.count);
    static const struct expected_request invalid[] = {
        {items_path, 0, "{\"MediaContainer\":{\"size\":2}}", 0},
        {"/hubs/continueWatching?count=5", -1, "{\"MediaContainer\":{\"Hub\":{}}}", 0},
    };
    assert(check_continue(config, 0, &page, invalid, 2) == PV_RESPONSE && !page.page.count);

    static const char hub[] =
        "{\"MediaContainer\":{\"size\":2,\"Hub\":["
        "{\"hubIdentifier\":\"ignored.hub\",\"Metadata\":[{\"ratingKey\":99,\"type\":\"movie\"}]},"
        "{\"hubIdentifier\":\"home.continue\",\"size\":7,\"Metadata\":["
        "{\"ratingKey\":1,\"type\":\"movie\"},{\"ratingKey\":2,\"type\":\"movie\"},"
        "{\"ratingKey\":3,\"type\":\"movie\"},{\"ratingKey\":4,\"type\":\"movie\"},"
        "{\"ratingKey\":44,\"type\":\"track\"},"
        "{\"ratingKey\":5,\"type\":\"episode\",\"viewOffset\":30000,\"duration\":250000,"
        "\"parentRatingKey\":205,\"grandparentRatingKey\":\"200\"},"
        "{\"ratingKey\":6,\"type\":\"movie\"}]}]}}";
    static const struct expected_request grouped[] = {
        {items_path, 4, NULL, 404}, {"/hubs/continueWatching?count=9", -1, hub, 0},
    };
    assert(check_continue(config, 4, &page, grouped, 2) == PV_OK);
    assert(page.page.total == 6 && page.page.count == 2 && !strcmp(page.page.items[0].id, "5"));
    assert(page.page.items[0].resume_seconds == 30);
    assert(!strcmp(page.positions[0].show_id, "200") && !strcmp(page.positions[0].season.id, "205"));

    struct pv_item metadata;
    mock_body = "{\"MediaContainer\":{\"size\":1,\"Metadata\":["
                "{\"ratingKey\":500,\"type\":\"movie\",\"duration\":5500120,\"viewCount\":\"1\"}]}}";
    assert(pv_plex_watch_item(config, "500", &metadata) == PV_OK);
    assert(metadata.duration_ms == 5500120 && metadata.has_watch_state && !metadata.resume_seconds);
    assert(!strcmp(last_url + sizeof origin - 1, "/library/metadata/500"));
    assert(pv_plex_watch_item(config, "501", &metadata) == PV_RESPONSE && !metadata.id[0]);
    mock_status = 403;
    assert(pv_plex_watch_item(config, "500", &metadata) == PV_AUTH);
    mock_status = 0;
}

int main(int argc, char **argv) {
    assert(argc == 4);
    const char *fixture = argv[1];
    const char *fallback = argv[2];
    const char *legacy = argv[3];
    const char *const paths[] = {fixture, fallback, legacy, NULL};
    struct pv_config config;
    remove(fixture);
    remove(fallback);
    remove(legacy);
    assert(pv_config_read(paths, &config) == PV_CONFIG);
    assert(!fopen(fixture, "rb"));
    write_fixture(legacy, "url=http://legacy.test:32400\r\ntoken=OLD_TEST_FIXTURE_ONLY\r\n");
    assert(pv_config_read(paths, &config) == PV_OK);
    assert(!strcmp(config.base, "http://legacy.test:32400"));
    write_fixture(fallback, "url=http://plexify.test:32400\r\ntoken=FALLBACK_TEST_FIXTURE_ONLY\r\n");
    assert(pv_config_read(paths, &config) == PV_OK);
    assert(!strcmp(config.base, "http://plexify.test:32400"));
    write_fixture(fixture, "url=https://test@plex.test:32400\r\ntoken=TEST_FIXTURE_ONLY\r\n");
    assert(pv_config_read(paths, &config) == PV_CONFIG);
    write_fixture(fixture, "url=http://plex.test:32400\r\ntoken=two words\r\n");
    assert(pv_config_read(paths, &config) == PV_CONFIG);
    write_fixture(fixture, "# Plexify settings\r\nurl=http://plex.test:32400/\r\n"
                  "token=TEST_FIXTURE_ONLY\r\nsection_id=17\r\nplaylist_id=\r\nlimit=5\r\n");
    assert(pv_config_read(paths, &config) == PV_OK);
    assert(!strcmp(config.base, origin) && strstr(config.headers, credential));
    assert(!remove(fixture));
    assert(!remove(fallback));
    assert(!remove(legacy));

    struct pv_page page;
    mock_body = "{\"MediaContainer\":{\"size\":7,\"Directory\":["
                "{\"type\":\"movie\",\"key\":\"1\",\"title\":\"Movies\"},"
                "{\"type\":\"artist\",\"key\":\"17\",\"title\":\"Music\"},"
                "{\"type\":\"show\",\"key\":\"6\",\"title\":\"Comedy Series\"},"
                "{\"type\":\"movie\",\"key\":2,\"title\":\"Kids\"},"
                "{\"type\":\"movie\",\"key\":3,\"title\":\"Indies\"},"
                "{\"type\":\"movie\",\"key\":4,\"title\":\"Classics\"},"
                "{\"type\":\"movie\",\"key\":\"/library/sections/5\",\"id\":5,\"title\":\"Film Club\"}]}}";
    assert(pv_video_libraries(&config, 0, &page) == PV_OK && page.total == 6 && page.count == 4);
    assert(!strcmp(page.items[0].id, "1") && page.items[0].kind == PV_MOVIE);
    assert(!strcmp(page.items[1].id, "6") && !strcmp(page.items[1].title, "Comedy Series"));
    assert(page.items[1].kind == PV_SHOW && !strcmp(page.items[2].id, "2"));
    assert(pv_video_libraries(&config, 4, &page) == PV_OK && page.total == 6 && page.count == 2);
    assert(!strcmp(page.items[1].id, "5") && !strcmp(page.items[1].title, "Film Club"));

    mock_body = "{\"MediaContainer\":{\"offset\":4,\"size\":1,\"totalSize\":5,\"Metadata\":["
                "{\"ratingKey\":\"100\",\"type\":\"movie\",\"title\":\"Caf\\u00e9\\nPreview\","
                "\"duration\":250000,\"viewOffset\":52000}]}}";
    assert(pv_library_items(&config, "5", PV_MOVIE, 4, &page) == PV_OK && page.total == 5 && page.count == 1);
    assert(!strcmp(page.items[0].id, "100") && !strcmp(page.items[0].title, "Caf\xc3\xa9 Preview"));
    assert(page.items[0].has_watch_state && page.items[0].resume_seconds == 52 && page.items[0].duration_ms == 250000);
    assert(strstr(last_url, "/library/sections/5/all?type=1"));
    assert(strstr(last_url, "X-Plex-Container-Start=4&X-Plex-Container-Size=4"));
    assert(pv_library_items(&config, "5", PV_MOVIE, 0, &page) == PV_RESPONSE && page.count == 0);
    mock_body = "{\"MediaContainer\":{\"size\":0,\"totalSize\":5}}";
    assert(pv_library_items(&config, "5", PV_MOVIE, 4, &page) == PV_RESPONSE);
    assert(pv_library_items(&config, "5", PV_MOVIE, 8, &page) == PV_OK && page.count == 0 && page.total == 5);
    mock_body = "{\"MediaContainer\":{\"size\":1,\"totalSize\":8,\"Metadata\":["
                "{\"ratingKey\":\"100\",\"type\":\"movie\",\"title\":\"Copied first page\"}]}}";
    assert(pv_library_items(&config, "5", PV_MOVIE, 4, &page) == PV_RESPONSE);

    mock_body = "{\"MediaContainer\":{\"offset\":0,\"size\":1,\"totalSize\":1,\"Metadata\":["
                "{\"ratingKey\":\"200\",\"type\":\"show\",\"title\":\"Comedy Show\",\"key\":\"/library/metadata/200/children\"}]}}";
    assert(pv_library_items(&config, "6", PV_SHOW, 0, &page) == PV_OK && page.count == 1);
    assert(!strcmp(page.items[0].id, "200") && page.items[0].kind == PV_SHOW);
    assert(strstr(last_url, "/library/sections/6/all?type=2"));

    // Servers may return an unpaginated list. Slice it using the requested offset.
    mock_body = "{\"MediaContainer\":{\"size\":\"5\",\"Metadata\":["
                "{\"ratingKey\":\"201\",\"type\":\"season\",\"index\":0},"
                "{\"ratingKey\":\"202\",\"type\":\"season\",\"title\":\"Season 1\"},"
                "{\"ratingKey\":\"203\",\"type\":\"season\",\"title\":\"Season 2\"},"
                "{\"ratingKey\":\"204\",\"type\":\"season\",\"title\":\"Season 3\"},"
                "{\"ratingKey\":\"205\",\"type\":\"season\",\"index\":4}]}}";
    assert(pv_children(&config, "200", PV_SEASON, 0, &page) == PV_OK && page.total == 5 && page.count == 4);
    assert(page.items[0].kind == PV_SEASON && !strcmp(page.items[0].title, "Specials"));
    assert(strstr(last_url, "/library/metadata/200/children?excludeAllLeaves=1"));
    assert(pv_children(&config, "200", PV_SEASON, 4, &page) == PV_OK && page.total == 5 && page.count == 1);
    assert(!strcmp(page.items[0].id, "205") && !strcmp(page.items[0].title, "Season 4"));
    assert(strstr(last_headers, "X-Plex-Container-Start: 4\r\nX-Plex-Container-Size: 4\r\n"));

    mock_body = "{\"MediaContainer\":{\"offset\":\"4\",\"size\":\"1\",\"totalSize\":\"5\",\"Metadata\":["
                "{\"ratingKey\":301,\"type\":\"episode\",\"title\":\"Finale\"}]}}";
    assert(pv_children(&config, "205", PV_EPISODE, 4, &page) == PV_OK && page.total == 5 && page.count == 1);
    assert(page.items[0].kind == PV_EPISODE && !strcmp(page.items[0].id, "301") && !strcmp(page.items[0].title, "Finale"));
    char episode_id[sizeof page.items[0].id];
    strcpy(episode_id, page.items[0].id);
    assert(!strcmp(last_url + sizeof origin - 1, "/library/metadata/205/children"));
    assert(pv_children(&config, "205", PV_EPISODE, 0, &page) == PV_RESPONSE && page.count == 0);
    assert(pv_children(&config, "205", PV_SEASON, 4, &page) == PV_RESPONSE && page.count == 0);
    mock_body = "{\"MediaContainer\":{\"size\":0}}";
    assert(pv_children(&config, "205", PV_EPISODE, 0, &page) == PV_OK && !page.total && !page.count);

    int previous = calls;
    assert(pv_library_items(&config, "5/../../music", PV_MOVIE, 0, &page) == PV_RESPONSE && calls == previous);
    assert(pv_library_items(&config, "5", PV_EPISODE, 0, &page) == PV_RESPONSE && calls == previous);
    assert(pv_children(&config, "205/200", PV_EPISODE, 0, &page) == PV_RESPONSE && calls == previous);
    assert(pv_children(&config, "205", PV_MOVIE, 0, &page) == PV_RESPONSE && calls == previous);
    mock_status = 401;
    assert(pv_video_libraries(&config, 0, &page) == PV_AUTH);
    assert(pv_children(&config, "205", PV_EPISODE, 0, &page) == PV_AUTH);
    mock_status = NET_ECONNECT;
    assert(pv_video_libraries(&config, 0, &page) == PV_OFFLINE);
    mock_status = 0;
    mock_body = "{\"MediaContainer\":{\"Directory\":[}}";
    assert(pv_video_libraries(&config, 0, &page) == PV_RESPONSE);

    test_next_episode(&config);
    test_watch_state(&config);

    struct pv_video_request request;
    mock_body = "{\"MediaContainer\":{\"transcodeDecisionCode\":1001}}";
    assert(pv_video_prepare(&config, "100", &request) == PV_OK);
    assert(strstr(last_url, "/video/:/transcode/universal/decision?"));
    assert(strstr(request.url, "/video/:/transcode/universal/start.mkv?"));
    assert(!strcmp(strchr(last_url, '?'), strchr(request.url, '?')));
    assert(strstr(request.url, "%2Flibrary%2Fmetadata%2F100&protocol=http"));
    assert(strstr(request.url, "&offset=0&"));
    assert(strstr(request.url, "directPlay=0&directStream=0&directStreamAudio=0"));
    assert(strstr(request.url, "videoResolution=320x180") && strstr(request.url, "audioChannelCount=2"));
    assert(strstr(request.url, "videoBitrate=600&maxVideoBitrate=600"));
    assert(!strstr(request.url, "TEST_FIXTURE_ONLY") && strstr(request.headers, credential));
    assert(strstr(last_headers, "videoCodec=h264&audioCodec=aac"));
    const char frame_limit[] = "add-limitation(scope=videoCodec&scopeName=h264&type=upperBound"
                               "&name=video.frameRate&value=30)";
    assert(strstr(last_headers, frame_limit) && strstr(request.headers, frame_limit));
    assert(strlen(request.session) == 36 && strstr(request.stop_url, request.session));
    pv_video_stop_session(&request);
    assert(stop_calls == 1);
    char first_session[40];
    strcpy(first_session, request.session);
    assert(pv_video_prepare_at(&config, episode_id, 267, &request) == PV_OK);
    assert(strstr(request.url, "%2Flibrary%2Fmetadata%2F301&protocol=http"));
    assert(strstr(request.url, "&offset=267&"));
    assert(strstr(request.url, "videoResolution=320x180&videoBitrate=600&maxVideoBitrate=600"));
    assert(!strcmp(strchr(last_url, '?'), strchr(request.url, '?')));
    assert(strcmp(first_session, request.session));
    assert(pv_video_prepare_quality(&config, episode_id, 267, PV_QUALITY_HIGH, &request) == PV_OK);
    assert(strstr(request.url, "videoResolution=640x360&videoBitrate=2000&maxVideoBitrate=2000"));
    assert(strstr(request.url, "&offset=267&"));
    assert(!strcmp(strchr(last_url, '?'), strchr(request.url, '?')));
    assert(strstr(last_headers, frame_limit) && strstr(request.headers, frame_limit));

    mock_body = "{\"MediaContainer\":{\"generalDecisionCode\":4005}}";
    assert(pv_video_prepare(&config, "100", &request) == PV_TRANSCODE && !request.url[0]);
    previous = calls;
    assert(pv_video_prepare(&config, "100&auth=bad", &request) == PV_RESPONSE && calls == previous);
    assert(pv_video_prepare_at(&config, "100", -1, &request) == PV_RESPONSE &&
           calls == previous && !request.url[0]);
    assert(pv_video_prepare_quality(&config, "100", 0, (enum pv_quality)99, &request) == PV_RESPONSE &&
           calls == previous && !request.url[0]);
    puts("Plex Video passed library browsing, shared Continue Watching, next episode resolution, and both transcode qualities");
    return 0;
}
