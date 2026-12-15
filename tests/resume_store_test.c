// Store tests use a scratch file passed as the only command-line argument.
#include "resume_store.h"

#include <assert.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static struct pv_resume_store store, loaded;
static const char server[] = "http://plex.test:32400";
static const char other[] = "https://other.test/plex";

static void write_file(const char *path, const char *bytes) {
    FILE *file = fopen(path, "wb");
    assert(file);
    assert(fputs(bytes, file) != EOF);
    assert(!fclose(file));
}

static void check_persistence(const char *path) {
    const struct pv_item movie = {.id = "41", .title = "A movie", .kind = PV_MOVIE};
    const struct pv_item episode = {.id = "42", .title = "Caf\xc3\xa9\t\r\nEpisode", .kind = PV_EPISODE};
    const struct pv_episode_position position = {
        .show_id = "20", .show_title = "Show \xce\x94",
        .season = {.id = "22", .title = "Season\t2", .kind = PV_SEASON},
        .season_index = 1, .episode_index = 3,
    };
    assert(!pv_resume_load(path, &loaded) && loaded.count == 0);
    assert(!pv_resume_put(&store, server, &movie, NULL, 0));
    assert(!pv_resume_put(&store, server, &episode, NULL, 62));
    assert(!pv_resume_put(&store, "http://plex.test?X-Plex-Token=test", &movie, NULL, 1234));
    assert(pv_resume_put(&store, server, &movie, NULL, 1234));
    assert(pv_resume_put(&store, other, &movie, NULL, 900));
    assert(pv_resume_put(&store, server, &episode, &position, 62));
    assert(!pv_resume_put(&store, server, &episode, &position, 62));
    assert(pv_resume_put(&store, server, &movie, NULL, 1320));
    assert(!pv_resume_save(path, &store));

    assert(!pv_resume_load(path, &loaded) && loaded.count == 3);
    assert(pv_resume_find(&loaded, server, "41")->seconds == 1320);
    assert(pv_resume_find(&loaded, other, "41")->seconds == 900);
    const struct pv_resume_entry *entry = pv_resume_find(&loaded, server, "42");
    assert(entry->seconds == 62 && entry->item.kind == PV_EPISODE);
    assert(!strcmp(entry->item.title, episode.title));
    assert(!strcmp(entry->position.show_id, position.show_id));
    assert(!strcmp(entry->position.show_title, position.show_title));
    assert(!strcmp(entry->position.season.id, position.season.id));
    assert(!strcmp(entry->position.season.title, position.season.title));
    assert(entry->position.season.kind == PV_SEASON);
    assert(entry->position.season_index == 1 && entry->position.episode_index == 3);
    struct pv_page page;
    pv_resume_page(&loaded, server, 0, &page);
    assert(page.total == 2 && page.count == 2 && !strcmp(page.items[0].id, "41"));
    pv_resume_page(&loaded, server, 1, &page);
    assert(page.total == 2 && page.count == 1 && !strcmp(page.items[0].id, "42"));
    pv_resume_page(&loaded, server, 20, &page);
    assert(page.total == 2 && !page.count);

    loaded.entries[0].seconds = -1;
    assert(pv_resume_save(path, &loaded) < 0);
    assert(!pv_resume_load(path, &loaded) && pv_resume_find(&loaded, server, "41")->seconds == 1320);
    assert(pv_resume_remove(&loaded, server, "41") && !pv_resume_remove(&loaded, server, "41"));
    assert(!pv_resume_save(path, &loaded));
    assert(!pv_resume_load(path, &loaded) && loaded.count == 2);
    assert(!pv_resume_find(&loaded, server, "41") && pv_resume_find(&loaded, other, "41"));

    // Plex's Continue Watching hub provides IDs without their positions in the season lists.
    struct pv_episode_position remote = position;
    remote.season_index = remote.episode_index = -1;
    assert(pv_resume_put(&loaded, server, &episode, &remote, 90));
    assert(!pv_resume_save(path, &loaded) && !pv_resume_load(path, &loaded));
    entry = pv_resume_find(&loaded, server, "42");
    assert(entry && entry->seconds == 90 && entry->position.season_index == -1 &&
           entry->position.episode_index == -1);
}

static void check_bounds(const char *path) {
    store.count = 0;
    struct pv_item movie = {.title = "Feature", .kind = PV_MOVIE};
    for (int i = 1; i <= PV_RESUME_LIMIT + 1; ++i) {
        snprintf(movie.id, sizeof movie.id, "%d", i);
        assert(pv_resume_put(&store, server, &movie, NULL, i));
    }
    assert(store.count == PV_RESUME_LIMIT && !pv_resume_find(&store, server, "1"));
    struct pv_page page;
    pv_resume_page(&store, server, 4, &page);
    assert(page.total == PV_RESUME_LIMIT && page.count == PV_PAGE_SIZE);
    assert(page.items[0].id[0] && atoi(page.items[0].id) == PV_RESUME_LIMIT - 3);

    char long_server[384];
    const char prefix[] = "http://plex.test/";
    memset(long_server, 'a', sizeof long_server - 1);
    memcpy(long_server, prefix, sizeof prefix - 1);
    long_server[sizeof long_server - 1] = '\0';
    struct pv_item long_episode = {.kind = PV_EPISODE};
    struct pv_episode_position long_position = {.season.kind = PV_SEASON, .season_index = INT_MAX,
                                                 .episode_index = INT_MAX};
    memset(long_episode.id, '9', sizeof long_episode.id - 1);
    memset(long_episode.title, 'x', sizeof long_episode.title - 1);
    memset(long_position.season.id, '8', sizeof long_position.season.id - 1);
    memset(long_position.season.title, 'y', sizeof long_position.season.title - 1);
    memset(long_position.show_id, '7', sizeof long_position.show_id - 1);
    memset(long_position.show_title, 'z', sizeof long_position.show_title - 1);
    assert(pv_resume_put(&store, long_server, &long_episode, &long_position, INT_MAX));
    assert(!pv_resume_save(path, &store));
    assert(!pv_resume_load(path, &loaded));
    const struct pv_resume_entry *entry = pv_resume_find(&loaded, long_server, long_episode.id);
    assert(entry && entry->seconds == INT_MAX && !strcmp(entry->position.show_title, long_position.show_title));
}

int main(int argc, char **argv) {
    assert(argc == 2);
    const char *path = argv[1];
    check_persistence(path);
    check_bounds(path);
    write_file(path, "PlexVideo Resume 2\n");
    assert(pv_resume_load(path, &loaded) < 0 && !loaded.count);
    write_file(path, "PlexVideo Resume 1\nhttp://plex.test\t41\t0\t9999999999999\t41\t\t\t0\t0\t\t\n");
    assert(pv_resume_load(path, &loaded) < 0 && !loaded.count);
    write_file(path, "PlexVideo Resume 1\nhttp://plex.test\t41\t0\t30\t41\t\t\t0\t0\t\t");
    assert(pv_resume_load(path, &loaded) < 0 && !loaded.count);
    assert(!remove(path));
    puts("Plex Video resume checkpoints passed persistence, server isolation, pagination, and validation");
    return 0;
}
