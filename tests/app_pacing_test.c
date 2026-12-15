// Test the real app with a mock phone, Plex library, and decode worker.
// GPL-3.0-or-later.
#define _POSIX_C_SOURCE 200809L
#include <assert.h>
#include <time.h>
#include "../plex_timeline.h"

static const char *resume_test_path;
#define PV_RESUME_PATH resume_test_path
#include "../app.c"

static int transport_visible, transport_supported, transport_paused, screen_has_picture;
static unsigned decoder_generation, decoder_reads, submitted, last_submitted;
static unsigned picture_clears, starts, stops;
#ifndef PLEXVIDEO_UPSTREAM
static double transport_interval;
#endif
static unsigned mock_volume = PV_VOLUME_DEFAULT;
static enum pv_quality mock_quality;
static enum video_state playback_state;
static int playback_has_position, playback_seconds, played_start_seconds;
static int visible_rows, can_play, can_back, can_next, can_resume, high_quality;
static char volume_label[40], resume_time[32], settings_volume[32];
static int displayed_theme = -1, displayed_icon = -1;
static char first_row[160], heading[160], played_id[40];
static atomic_uint next_lookups, completed_lookups;
static atomic_int hold_next_lookup;
static const struct timespec poll_delay = {.tv_nsec = 1000000};
static const char fixture_server[] = "http://plex.test:32400";
static const int64_t fixture_movie_duration = 5730250;
static const int64_t fixture_episode_duration = 930500;
static atomic_int plex_online, plex_empty_hub, plex_movie_seconds, plex_episode_seconds, plex_episode_finished;

struct timeline_event {
    char id[40];
    enum pv_timeline_state state;
    int64_t time_ms, duration_ms;
};

static pthread_mutex_t timeline_lock = PTHREAD_MUTEX_INITIALIZER;
static struct timeline_event timeline_events[32];
static unsigned timeline_count;

static int intro_visible, audio_focus, changed;
static unsigned active_style, active_icon;
static int saved_icon = 6;  // A Vice Pink choice saved by an earlier release.
double phone_now(void) { return 10; }
static int setting_key(const char *key) {
    return !strcmp(key, "theme") || !strcmp(key, "icon") ||
           !strcmp(key, "volume") || !strcmp(key, "quality");
}
int phone_pref_int(const char *key, int fallback) {
    assert(setting_key(key));
    if (!strcmp(key, "icon")) {
        assert(fallback == 0);  // New installs match the theme.
        return saved_icon;
    }
    return fallback;
}
int phone_pref_set_int(const char *key, int value) {
    assert(setting_key(key) && value >= 0 && value <= 100);
    if (!strcmp(key, "icon")) {
        assert(value <= 8);
        saved_icon = value;
    }
    changed++;
    return 0;
}
void media_apply(unsigned next, unsigned choice) { active_style = next; active_icon = choice; }
void media_plex_active(int active) { audio_focus = active; }

void phone_int(int i, int32_t value) {
    assert(i != 3);  // Reserved for FruitBasket focus.
    if (i == 6) displayed_theme = value;
    if (i == 5) displayed_icon = value;
    if (i == 4) intro_visible = value;
    if (page == LIBRARY_PAGE) {
        if (i == 0) visible_rows = value;
        if (i == 1) can_play = value;
        if (i == 2) can_back = value;
    } else {
        if (i == 0) can_next = value;
        if (i == 2) screen_has_picture = value;
    }
}

void phone_text(int i, const char *text) {
    if (i == 4) snprintf(heading, sizeof heading, "%s", text);
    if (page == SETTINGS_PAGE) {
        if (i == 6) assert(!strcmp(text, style_names[active_style]));
        if (i == 7) high_quality = !strcmp(text, "High");
        if (i == 8) snprintf(settings_volume, sizeof settings_volume, "%s", text);
    }
    if (page == LIBRARY_PAGE) {
        if (i == 6) {
            can_resume = !strcmp(text, "Resume");
            assert(can_resume || !strcmp(text, "Play"));
        }
        if (i == 9) snprintf(resume_time, sizeof resume_time, "%s", text);
        assert(!strstr(text, "~n~"));
    }
    if (i == 0 && page == LIBRARY_PAGE) snprintf(first_row, sizeof first_row, "%s", text);
    if (i == 0 && page == PLAYER_PAGE) snprintf(volume_label, sizeof volume_label, "%s", text);
}
#ifdef PLEXVIDEO_UPSTREAM
int phone_live_picture_supported(void) { return transport_supported; }
int phone_live_picture_visible(void) { return transport_visible; }
#else
int phone_video_supported(void) { return transport_supported; }
int phone_video_visible(void) { return transport_visible; }
double phone_video_interval(void) { return transport_interval; }
#endif
void phone_log(const char *format, ...) { (void)format; }

int phone_picture(int slot, const void *bc7, uint32_t size) {
    if (slot == PIC_WALLPAPER) {
        assert(size == 16384 && bc7 == wallpaper[active_style]);
        return 0;
    }
    assert(slot == PIC_DISPLAY);
    if (!bc7) {
        assert(!size);
        ++picture_clears;
        return 0;
    }
    assert(size == VIDEO_BC7_BYTES && transport_visible && transport_supported);
    unsigned generation;
    memcpy(&generation, bc7, sizeof generation);
    assert(generation > last_submitted);
    last_submitted = generation;
    ++submitted;
    return 0;
}

int video_frame(unsigned *generation, uint8_t bc7[VIDEO_BC7_BYTES]) {
    ++decoder_reads;
    if (*generation == decoder_generation) return 0;
    *generation = decoder_generation;
    memcpy(bc7, generation, sizeof *generation);
    return 1;
}

int video_start_at(const struct pv_config *config, const char *movie_id, int seconds) {
    assert(!strcmp(config->base, fixture_server));
    snprintf(played_id, sizeof played_id, "%s", movie_id);
    ++starts;
    played_start_seconds = seconds;
    playback_has_position = 0;
    playback_seconds = 0;
    playback_state = VIDEO_PLAYING;
    return 0;
}

int video_start(const struct pv_config *config, const char *movie_id) {
    return video_start_at(config, movie_id, 0);
}

void video_status(struct video_status *status) {
    *status = (struct video_status){
        .state = playback_state, .has_position = playback_has_position,
        .position_seconds = playback_seconds,
    };
}

void video_pause(int is_paused) {
    transport_paused = is_paused;
    if (is_paused && playback_state == VIDEO_PLAYING) playback_state = VIDEO_PAUSED;
    if (!is_paused && playback_state == VIDEO_PAUSED) playback_state = VIDEO_PLAYING;
}
void video_audio_tick(void) { assert(transport_visible && transport_supported); }
void video_set_volume(unsigned value) { mock_volume = value; }
void video_set_quality(enum pv_quality value) { mock_quality = value; }
void video_stop(void) {
    ++stops;
    playback_state = VIDEO_IDLE;
    playback_has_position = 0;
}
void video_shutdown(void) {}

int pv_config_read(const char *const paths[], struct pv_config *config) {
    assert(!strcmp(paths[0], PLEX_CONFIG_APP));
    assert(!strcmp(paths[1], PLEX_CONFIG));
    assert(!strcmp(paths[2], PLEX_CONFIG_SIXIFY));
    assert(!strcmp(paths[3], PLEX_CONFIG_PLEXIFY));
    assert(!strcmp(paths[4], PLEX_CONFIG_LEGACY) && !paths[5]);
    *config = (struct pv_config){.base = "http://plex.test:32400"};
    return PV_OK;
}

int pv_video_libraries(const struct pv_config *config, int start, struct pv_page *result) {
    (void)config;
    assert(start == 0);
    *result = (struct pv_page){.count = 2, .total = 2, .items = {
        {.id = "1", .title = "Movies", .kind = PV_MOVIE},
        {.id = "2", .title = "TV Shows", .kind = PV_SHOW},
    }};
    return PV_OK;
}

static struct pv_item remote_movie(void) {
    return (struct pv_item){
        .id = "10", .title = "Fixture movie", .kind = PV_MOVIE,
        .has_watch_state = 1, .resume_seconds = atomic_load(&plex_movie_seconds),
        .duration_ms = fixture_movie_duration,
    };
}

static struct pv_item remote_episode(void) {
    return (struct pv_item){
        .id = "41", .title = "Second episode", .kind = PV_EPISODE,
        .has_watch_state = 1, .resume_seconds = atomic_load(&plex_episode_seconds),
        .duration_ms = fixture_episode_duration,
    };
}

int pv_plex_continue(const struct pv_config *config, int offset, struct pv_watch_page *result) {
    assert(!strcmp(config->base, fixture_server));
    *result = (struct pv_watch_page){0};
    if (!atomic_load(&plex_online)) return PV_OFFLINE;
    assert(offset == 0);
    if (atomic_load(&plex_empty_hub)) return PV_OK;
    result->page.items[0] = remote_movie();
    result->page.count = 1;
    if (!atomic_load(&plex_episode_finished)) {
        result->page.items[1] = remote_episode();
        result->positions[1] = (struct pv_episode_position){
            .show_id = "24", .show_title = "Fifth show",
            .season = {.id = "30", .title = "Season 1", .kind = PV_SEASON},
            .season_index = -1, .episode_index = -1,
        };
        ++result->page.count;
    }
    result->page.total = result->page.count;
    return PV_OK;
}

int pv_plex_watch_item(const struct pv_config *config, const char *id, struct pv_item *result) {
    assert(!strcmp(config->base, fixture_server));
    if (!atomic_load(&plex_online)) return PV_OFFLINE;
    if (!strcmp(id, "10")) *result = remote_movie();
    else if (!strcmp(id, "41")) *result = remote_episode();
    else return PV_RESPONSE;
    return PV_OK;
}

int pv_plex_timeline(const struct pv_config *config, const char *id, enum pv_timeline_state state,
                     int64_t time_ms, int64_t duration_ms) {
    assert(!strcmp(config->base, fixture_server));
    if (!atomic_load(&plex_online)) return PV_OFFLINE;
    pthread_mutex_lock(&timeline_lock);
    assert(timeline_count < sizeof timeline_events / sizeof timeline_events[0]);
    struct timeline_event *event = &timeline_events[timeline_count++];
    *event = (struct timeline_event){.state = state, .time_ms = time_ms, .duration_ms = duration_ms};
    snprintf(event->id, sizeof event->id, "%s", id);
    if (state == PV_TIMELINE_STOPPED) {
        if (!strcmp(id, "10")) atomic_store(&plex_movie_seconds, (int)(time_ms / 1000));
        if (!strcmp(id, "41") && time_ms == fixture_episode_duration)
            atomic_store(&plex_episode_finished, 1);
    }
    pthread_mutex_unlock(&timeline_lock);
    return PV_OK;
}

int pv_library_items(const struct pv_config *config, const char *id, enum pv_item_kind kind,
                     int start, struct pv_page *result) {
    (void)config;
    if (kind == PV_MOVIE) {
        assert(!strcmp(id, "1") && start == 0);
        *result = (struct pv_page){.count = 1, .total = 1, .items = {
            {.id = "10", .title = "Fixture movie", .kind = PV_MOVIE},
        }};
        if (atomic_load(&plex_online)) result->items[0] = remote_movie();
    } else {
        assert(kind == PV_SHOW && !strcmp(id, "2"));
        assert(start == 0 || start == PV_PAGE_SIZE);
        if (start == 0) {
            *result = (struct pv_page){.count = 4, .total = 5, .items = {
                {.id = "20", .title = "First show", .kind = PV_SHOW},
                {.id = "21", .title = "Second show", .kind = PV_SHOW},
                {.id = "22", .title = "Third show", .kind = PV_SHOW},
                {.id = "23", .title = "Fourth show", .kind = PV_SHOW},
            }};
        } else {
            *result = (struct pv_page){.count = 1, .total = 5, .items = {
                {.id = "24", .title = "Fifth show", .kind = PV_SHOW},
            }};
        }
    }
    return PV_OK;
}

int pv_children(const struct pv_config *config, const char *id, enum pv_item_kind kind,
                int start, struct pv_page *result) {
    (void)config;
    assert(start == 0);
    if (kind == PV_SEASON) {
        assert(!strcmp(id, "24"));
        *result = (struct pv_page){.count = 2, .total = 2, .items = {
            {.id = "30", .title = "Season 1", .kind = PV_SEASON},
            {.id = "31", .title = "Season 2", .kind = PV_SEASON},
        }};
    } else if (!strcmp(id, "30")) {
        assert(kind == PV_EPISODE);
        *result = (struct pv_page){.count = 2, .total = 2, .items = {
            {.id = "40", .title = "Pilot", .kind = PV_EPISODE},
            {.id = "41", .title = "Second episode", .kind = PV_EPISODE},
        }};
    } else {
        assert(kind == PV_EPISODE && !strcmp(id, "31"));
        *result = (struct pv_page){.count = 1, .total = 1, .items = {
            {.id = "50", .title = "Finale", .kind = PV_EPISODE},
        }};
    }
    return PV_OK;
}

int pv_next_episode(const struct pv_config *config, const struct pv_episode_position *position,
                    const struct pv_item *episode, struct pv_episode_next *result) {
    assert(episode->kind == PV_EPISODE && !strcmp(position->show_id, "24"));
    atomic_fetch_add(&next_lookups, 1);
    while (atomic_load(&hold_next_lookup)) nanosleep(&poll_delay, NULL);

    *result = (struct pv_episode_next){0};
    if (!strcmp(episode->id, "40")) {
        assert(!strcmp(position->season.id, "30") && position->season_index == 0 &&
               position->episode_index == 0);
        result->position = *position;
        result->position.episode_index = 1;
    } else if (!strcmp(episode->id, "41")) {
        int known_position = position->season_index == 0 && position->episode_index == 1;
        int unresolved_position = position->season_index == -1 && position->episode_index == -1;
        assert(!strcmp(position->season.id, "30") && (known_position || unresolved_position));
        result->position = *position;
        result->position.season = (struct pv_item){.id = "31", .title = "Season 2", .kind = PV_SEASON};
        result->position.season_index = 1;
        result->position.episode_index = 0;
    } else {
        assert(!strcmp(episode->id, "50") && !strcmp(position->season.id, "31") &&
               position->season_index == 1 && position->episode_index == 0);
    }
    if (result->position.season.id[0]) {
        pv_children(config, result->position.season.id, PV_EPISODE, 0, &result->page);
        result->episode = result->page.items[result->position.episode_index];
    }
    atomic_fetch_add(&completed_lookups, 1);
    return PV_OK;
}

const char *pv_error_text(int error) { (void)error; return "Mock error"; }

static void prepare_player(double interval) {
    selected = (struct pv_item){.id = "42", .title = "Fixture movie", .kind = PV_MOVIE};
    page = PLAYER_PAGE;
    opened = 1;
    paused = start_pending = display_visible = 0;
    transport_visible = transport_supported = 1;
    transport_paused = 0;
#ifdef PLEXVIDEO_UPSTREAM
    assert(interval == 1.0 / 30.0);
#else
    transport_interval = interval;
#endif
    playback_state = VIDEO_PLAYING;
    playback_has_position = 0;
    decoder_generation = decoder_reads = submitted = last_submitted = picture_clears = stops = 0;
    reset_picture();
}

static void play_one_second(int source_fps, double interval, unsigned expected_submissions) {
    static const int tick_delays_ms[] = {11, 17, 7, 13, 9};
    prepare_player(interval);
    size_t tick = 0;
    int elapsed_ms = 0;
    while (elapsed_ms < 1000) {
        decoder_generation = 1 + (unsigned)(elapsed_ms * source_fps / 1000);
        app_tick(10.0 + elapsed_ms / 1000.0);
        elapsed_ms += tick_delays_ms[tick++ % (sizeof tick_delays_ms / sizeof tick_delays_ms[0])];
    }
    assert(submitted == expected_submissions && screen_has_picture);
    if (expected_submissions == (unsigned)source_fps) assert(last_submitted == submitted);
}

static void foreground_loss(void) {
    prepare_player(1.0 / 30.0);
    decoder_generation = 1;
    app_tick(10);
    assert(submitted == 1 && screen_has_picture && !transport_paused && audio_focus);
    unsigned initial_reads = decoder_reads, initial_clears = picture_clears;
    transport_visible = 0;
    decoder_generation = 2;
    app_tick(10.034);
    app_tick(10.068);
    assert(decoder_reads == initial_reads && submitted == 1 && !audio_focus);
    assert(picture_clears == initial_clears + 1 && !screen_has_picture && transport_paused);

    transport_visible = 1;
    app_tick(10.102);
    assert(submitted == 2 && last_submitted == 2 && screen_has_picture && !transport_paused);
    app_event(PHONE_EV_PAGE(0));
    decoder_generation = 3;
    app_tick(10.136);
    assert(stops == 1 && submitted == 2 && !screen_has_picture && !audio_focus);
}

static void wait_catalog(void) {
    for (int attempt = 0; attempt < 1000 && (listing.busy || continue_waiting); ++attempt) {
        app_tick(10);
        if (listing.busy || continue_waiting) nanosleep(&poll_delay, NULL);
    }
    assert(!listing.busy && !continue_waiting);
}

static void check_list(int event, const char *title, const char *first, int rows, int has_back) {
    app_event(event);
    assert(listing.busy);
    wait_catalog();
    if (strcmp(heading, title) || strcmp(first_row, first))
        fprintf(stderr, "Expected Plex list %s / %s, got %s / %s\n", title, first, heading, first_row);
    assert(!strcmp(heading, title) && !strcmp(first_row, first));
    assert(visible_rows == rows && can_back == has_back && !can_play);
}

static void open_selection_at(int choice, const char *id, const char *title, int seconds) {
    app_event(choice);
    assert(can_play);
    assert(can_resume == (seconds > 0));
    char expected_time[32] = " ";
    if (seconds) snprintf(expected_time, sizeof expected_time, "%d:%02d:%02d",
                          seconds / 3600, seconds / 60 % 60, seconds % 60);
    assert(!strcmp(resume_time, expected_time));
    app_event(PHONE_EV_PAGE(PLAYER_PAGE));
    assert(!strcmp(heading, title) && !screen_has_picture);
    unsigned previous_starts = starts;
    for (int attempt = 0; attempt < 1000 && starts == previous_starts; ++attempt) {
        app_tick(10);
        if (starts == previous_starts) nanosleep(&poll_delay, NULL);
    }
    assert(starts == previous_starts + 1 && !strcmp(played_id, id));
    assert(played_start_seconds == seconds);
}

static void open_selection(int choice, const char *id, const char *title) {
    open_selection_at(choice, id, title, 0);
}

static void close_selection(void) {
    unsigned previous_stops = stops;
    app_event(PHONE_EV_PAGE(LIBRARY_PAGE));
    assert(stops == previous_stops + 1 && can_play && can_back);
}

static void wait_next_button(void) {
    app_tick(10);
    for (int attempt = 0; attempt < 1000 && !can_next; ++attempt) {
        app_tick(10);
        if (!can_next) nanosleep(&poll_delay, NULL);
    }
    assert(can_next == 1);
}

static void expect_transition(unsigned previous_starts, const char *id, const char *title) {
    for (int attempt = 0; attempt < 1000 && starts == previous_starts; ++attempt) {
        app_tick(10);
        if (starts == previous_starts) nanosleep(&poll_delay, NULL);
    }
    assert(starts == previous_starts + 1 && !strcmp(played_id, id) && !strcmp(heading, title));
}

static void expect_stable_playback(unsigned expected_starts) {
    for (int i = 0; i < 20; ++i) {
        app_tick(10);
        nanosleep(&poll_delay, NULL);
    }
    assert(starts == expected_starts);
}

static void wait_lookup(const atomic_uint *counter, unsigned previous) {
    for (int attempt = 0; attempt < 1000 && atomic_load(counter) == previous; ++attempt) {
        app_tick(10);
        if (atomic_load(counter) == previous) nanosleep(&poll_delay, NULL);
    }
    assert(atomic_load(counter) > previous);
}

static void browse_episodes(void) {
    unsigned queries = atomic_load(&next_lookups), completed = atomic_load(&completed_lookups);
    atomic_store(&hold_next_lookup, 1);
    open_selection(EV_PV_PICK0, "40", "Pilot");
    wait_lookup(&next_lookups, queries);
    playback_state = VIDEO_EOF;
    close_selection();
    unsigned before = starts;
    atomic_store(&hold_next_lookup, 0);
    wait_lookup(&completed_lookups, completed);
    expect_stable_playback(before);  // An in-flight result cannot advance an exited player.

    open_selection(EV_PV_PICK0, "40", "Pilot");
    wait_next_button();
    before = starts;
    app_event(EV_PV_NEXT_EPISODE);
    app_event(EV_PV_NEXT_EPISODE);
    expect_transition(before, "41", "Second episode");
    expect_stable_playback(before + 1);

    wait_next_button();
    app_event(EV_PV_TOGGLE);
    assert(transport_paused);
    transport_visible = 0;
    playback_state = VIDEO_EOF;
    before = starts;
    expect_stable_playback(before);
    transport_visible = 1;
    expect_stable_playback(before);  // A paused player holds its final frame after focus returns.
    app_event(EV_PV_TOGGLE);
    expect_transition(before, "50", "Finale");
    playback_state = VIDEO_EOF;
    expect_stable_playback(before + 1);
    assert(!can_next);

    close_selection();
    assert(!strcmp(heading, "Season 2") && !strcmp(first_row, "Finale"));
}

static void browse_media(void) {
    page = LIBRARY_PAGE;
    opened = 0;
    check_list(PHONE_EV_PAGE(LIBRARY_PAGE), "Plex libraries", "Movies", 2, 0);
    check_list(EV_PV_PICK0, "Movies", "Fixture movie", 1, 1);
    open_selection(EV_PV_PICK0, "10", "Fixture movie");
    unsigned queries = atomic_load(&next_lookups);
    unsigned before = starts;
    playback_state = VIDEO_EOF;
    app_event(EV_PV_NEXT_EPISODE);
    expect_stable_playback(before);
    assert(!can_next && atomic_load(&next_lookups) == queries);
    close_selection();
    check_list(EV_PV_BACK, "Plex libraries", "Movies", 2, 0);
    check_list(EV_PV_PICK1, "TV Shows", "First show", PV_PAGE_SIZE, 1);
    check_list(EV_PV_NEXT, "TV Shows", "Fifth show", 1, 1);
    check_list(EV_PV_PICK0, "Fifth show", "Season 1", 2, 1);
    check_list(EV_PV_PICK0, "Season 1", "Pilot", 2, 1);
    browse_episodes();
    check_list(EV_PV_BACK, "Fifth show", "Season 1", 2, 1);
    check_list(EV_PV_BACK, "TV Shows", "Fifth show", 1, 1);
    check_list(EV_PV_PREV, "TV Shows", "First show", PV_PAGE_SIZE, 1);
    check_list(EV_PV_LIBRARIES, "Plex libraries", "Movies", 2, 0);
}

static void report_position(int seconds) {
    playback_has_position = 1;
    playback_seconds = seconds;
}

static void verify_seeking(void) {
    prepare_player(1.0 / 30.0);
    selected.duration_ms = 46000;
    progress_active = 0;
    unsigned before = starts;
    // No confirmed frame is available yet.
    app_event(EV_PV_FORWARD);
    assert(!start_pending);
    report_position(20);
    app_event(EV_PV_FORWARD);
    app_event(EV_PV_FORWARD);
    app_tick(10.1);
    assert(starts == before && start_pending && start_offset == 40);
    app_tick(10.3);
    assert(starts == before + 1 && played_start_seconds == 40 && !start_pending);
    report_position(42);
    progress_active = 0;
    app_event(EV_PV_FORWARD);
    app_tick(10.3);
    assert(played_start_seconds == 45 && !start_pending);
    report_position(7);
    progress_active = 0;
    app_event(EV_PV_TOGGLE);
    app_event(EV_PV_REWIND);
    app_tick(10.3);
    assert(paused && transport_paused && !audio_focus && played_start_seconds == 0);
    app_event(PHONE_EV_HIDDEN);
    assert(page == LIBRARY_PAGE && !start_pending && !audio_focus);
}

static void expect_saved_position(const char *id, int seconds) {
    static struct pv_resume_store on_disk;
    for (int attempt = 0; attempt < 1000; ++attempt) {
        app_tick(10);
        assert(pv_resume_load(resume_test_path, &on_disk) == 0);
        const struct pv_resume_entry *entry = pv_resume_find(&on_disk, fixture_server, id);
        if (seconds ? entry && entry->seconds == seconds : !entry) return;
        nanosleep(&poll_delay, NULL);
    }
    assert(!"saved position did not reach the expected value");
}

static void expect_continue_list(const char *first, int rows) {
    wait_catalog();
    app_event(EV_PV_CONTINUE);
    wait_catalog();
    assert(!listing.busy && !strcmp(heading, "Continue Watching"));
    assert(visible_rows == rows);
    if (rows) assert(!strcmp(first_row, first));
}

static void resume_on_startup(void) {
    transport_visible = transport_supported = 1;
#ifndef PLEXVIDEO_UPSTREAM
    transport_interval = 1.0 / 30.0;
#endif
    check_list(PHONE_EV_PAGE(LIBRARY_PAGE), "Plex libraries", "Movies", 2, 0);
    app_event(PHONE_EV_SHOWN);
    assert(intro_visible && active_style == 7 && active_icon == 6 && displayed_icon == 6);
    app_tick(10.99);
    assert(intro_visible);
    app_tick(11);
    assert(!intro_visible);
    app_event(PHONE_EV_PAGE(SETTINGS_PAGE));
    for (unsigned i = 0; i < 8; i++) {
        app_event(EV_PV_STYLE);
        assert(active_style == i && displayed_theme == (int)i);
        assert(active_icon == 6 && displayed_icon == 6 && saved_icon == 6);
    }
    for (int i = 1; i <= 9; i++) {
        int choice = (6 + i) % 9;
        app_event(EV_PV_ICON);
        assert(active_icon == (unsigned)choice && displayed_icon == choice && saved_icon == choice);
        assert(active_style == 7 && displayed_theme == 7);
    }
    for (int i = 5; i >= 0; i--) {
        app_event(EV_PV_ICON | PHONE_EV_LEFT);
        assert(active_icon == (unsigned)i && displayed_icon == i && saved_icon == i);
    }
    app_event(EV_PV_ICON | PHONE_EV_LEFT);
    assert(active_icon == 8 && displayed_icon == 8 && saved_icon == 8);
    app_event(EV_PV_ICON);
    assert(active_icon == 0 && displayed_icon == 0 && saved_icon == 0);
    app_event(EV_PV_STYLE);
    assert(active_style == 0 && displayed_theme == 0 && active_icon == 0);
    app_event(EV_PV_STYLE | PHONE_EV_LEFT);
    assert(active_style == 7 && displayed_theme == 7 && active_icon == 0);
    int before_volume = changed;
    app_event(EV_PV_VOLUME);
    assert(mock_volume == 55 && !strcmp(settings_volume, "55%"));
    app_event(EV_PV_VOLUME | PHONE_EV_LEFT);
    assert(changed == before_volume + 2 && mock_volume == 50);
    app_event(PHONE_EV_PAGE(LIBRARY_PAGE));
    assert(!intro_visible);
    app_event(PHONE_EV_HIDDEN);
    assert(intro_visible && !audio_focus && active_style == 7 && active_icon == 0);
    app_event(PHONE_EV_SHOWN);
    app_tick(11);
    assert(!intro_visible);
    expect_continue_list("Fixture movie", 1);
    app_event(EV_PV_PICK0);
    assert(can_resume && high_quality == (mock_quality == PV_QUALITY_HIGH));
    enum pv_quality initial_quality = mock_quality;
    app_event(PHONE_EV_PAGE(SETTINGS_PAGE));
    app_event(EV_PV_QUALITY);
    app_event(PHONE_EV_PAGE(LIBRARY_PAGE));
    assert(can_resume && mock_quality != initial_quality);
    assert(high_quality == (mock_quality == PV_QUALITY_HIGH));
    app_event(PHONE_EV_PAGE(SETTINGS_PAGE));
    app_event(EV_PV_QUALITY);
    app_event(PHONE_EV_PAGE(LIBRARY_PAGE));
    assert(can_resume && mock_quality == initial_quality);
    open_selection_at(EV_PV_PICK0, "10", "Fixture movie", 51);
    playback_state = VIDEO_EOF;
    expect_saved_position("10", 0);
    app_event(PHONE_EV_PAGE(LIBRARY_PAGE));
    wait_catalog();
    check_list(EV_PV_LIBRARIES, "Plex libraries", "Movies", 2, 0);
}

static void continue_watching(void) {
    expect_continue_list(NULL, 0);
    check_list(EV_PV_LIBRARIES, "Plex libraries", "Movies", 2, 0);
    check_list(EV_PV_PICK0, "Movies", "Fixture movie", 1, 1);
    open_selection(EV_PV_PICK0, "10", "Fixture movie");
    report_position(83);
    app_event(PHONE_EV_PAGE(LIBRARY_PAGE));
    expect_saved_position("10", 83);

    check_list(EV_PV_LIBRARIES, "Plex libraries", "Movies", 2, 0);
    check_list(EV_PV_PICK1, "TV Shows", "First show", PV_PAGE_SIZE, 1);
    check_list(EV_PV_NEXT, "TV Shows", "Fifth show", 1, 1);
    check_list(EV_PV_PICK0, "Fifth show", "Season 1", 2, 1);
    check_list(EV_PV_PICK0, "Season 1", "Pilot", 2, 1);
    open_selection(EV_PV_PICK1, "41", "Second episode");
    report_position(98);
    app_tick(30);  // The periodic checkpoint runs during uninterrupted playback.
    expect_saved_position("41", 98);
    report_position(105);
    app_event(EV_PV_TOGGLE);
    assert(transport_paused);
    expect_saved_position("41", 105);
    app_event(PHONE_EV_PAGE(LIBRARY_PAGE));

    expect_continue_list("Fifth show · Second episode", 2);
    open_selection_at(EV_PV_PICK1, "10", "Fixture movie", 83);
    unsigned before = starts;
    app_event(EV_PV_RESTART);
    expect_transition(before, "10", "Fixture movie");
    assert(played_start_seconds == 0);
    report_position(135);
    playback_state = VIDEO_EOF;
    expect_saved_position("10", 0);
    app_event(PHONE_EV_PAGE(LIBRARY_PAGE));

    expect_continue_list("Fifth show · Second episode", 1);
    open_selection_at(EV_PV_PICK0, "41", "Second episode", 105);
    wait_next_button();
    before = starts;
    playback_state = VIDEO_EOF;
    expect_transition(before, "50", "Finale");
    assert(played_start_seconds == 0);
    expect_saved_position("41", 0);
    app_event(PHONE_EV_PAGE(LIBRARY_PAGE));
    expect_continue_list(NULL, 0);
}

static int timeline_sent(const char *id, enum pv_timeline_state state, int64_t time_ms,
                         int64_t duration_ms) {
    int seen = 0;
    pthread_mutex_lock(&timeline_lock);
    for (unsigned i = 0; i < timeline_count; ++i) {
        const struct timeline_event *event = &timeline_events[i];
        if (event->state == state && event->time_ms == time_ms && !strcmp(event->id, id)) {
            assert(event->duration_ms == duration_ms);
            seen = 1;
            break;
        }
    }
    pthread_mutex_unlock(&timeline_lock);
    return seen;
}

static void expect_timeline(const char *id, enum pv_timeline_state state, int64_t time_ms,
                            int64_t duration_ms) {
    for (int attempt = 0; attempt < 1000; ++attempt) {
        app_tick(30);
        if (timeline_sent(id, state, time_ms, duration_ms)) return;
        nanosleep(&poll_delay, NULL);
    }
    assert(!"timeline report did not reach the Plex fixture");
}

static void sync_continue_watching(void) {
    const struct pv_item local_movie = {.id = "10", .title = "Fixture movie", .kind = PV_MOVIE};
    const struct pv_item local_only = {.id = "89", .title = "Local only", .kind = PV_MOVIE};
    assert(pv_resume_put(&resume_store, fixture_server, &local_movie, NULL, 55));
    assert(pv_resume_put(&resume_store, fixture_server, &local_only, NULL, 44));
    expect_continue_list("Local only", 2);

    atomic_store(&plex_movie_seconds, 128);
    atomic_store(&plex_episode_seconds, 205);
    atomic_store(&plex_online, 1);
    atomic_store(&plex_empty_hub, 1);
    expect_continue_list(NULL, 0);
    atomic_store(&plex_empty_hub, 0);
    expect_continue_list("Fixture movie", 2);
    open_selection_at(EV_PV_PICK0, "10", "Fixture movie", 128);
    report_position(150);
    expect_timeline("10", PV_TIMELINE_PLAYING, 150000, fixture_movie_duration);
    report_position(158);
    app_event(EV_PV_TOGGLE);
    expect_timeline("10", PV_TIMELINE_PAUSED, 158000, fixture_movie_duration);
    app_event(EV_PV_TOGGLE);
    report_position(164);
    app_event(PHONE_EV_PAGE(LIBRARY_PAGE));
    expect_timeline("10", PV_TIMELINE_STOPPED, 164000, fixture_movie_duration);

    // A newer position on another client also wins when navigating the library.
    atomic_store(&plex_movie_seconds, 199);
    wait_catalog();
    check_list(EV_PV_LIBRARIES, "Plex libraries", "Movies", 2, 0);
    check_list(EV_PV_PICK0, "Movies", "Fixture movie", 1, 1);
    open_selection_at(EV_PV_PICK0, "10", "Fixture movie", 199);
    app_event(PHONE_EV_PAGE(LIBRARY_PAGE));

    // An explicit Plex position of zero supersedes a stale local checkpoint.
    atomic_store(&plex_movie_seconds, 0);
    check_list(EV_PV_REFRESH, "Movies", "Fixture movie", 1, 1);
    open_selection_at(EV_PV_PICK0, "10", "Fixture movie", 0);
    app_event(PHONE_EV_PAGE(LIBRARY_PAGE));

    expect_continue_list("Fixture movie", 2);
    open_selection_at(EV_PV_PICK1, "41", "Second episode", 205);
    wait_next_button();
    unsigned before = starts;
    report_position(930);
    playback_state = VIDEO_EOF;
    expect_timeline("41", PV_TIMELINE_STOPPED, fixture_episode_duration, fixture_episode_duration);
    expect_transition(before, "50", "Finale");
    app_event(PHONE_EV_PAGE(LIBRARY_PAGE));
    expect_continue_list("Fixture movie", 1);

    atomic_store(&plex_online, 0);
    assert(pv_resume_remove(&resume_store, fixture_server, local_movie.id));
    assert(pv_resume_remove(&resume_store, fixture_server, local_only.id));
}

static void verify_shutdown_save(void) {
    static struct pv_resume_store on_disk;
    assert(pv_resume_load(resume_test_path, &on_disk) == 0);
    const struct pv_resume_entry *entry = pv_resume_find(&on_disk, fixture_server, "10");
    assert(entry && entry->seconds == 39);
    assert(timeline_sent("10", PV_TIMELINE_STOPPED, 39000, fixture_movie_duration));
    puts("Netsix passed saved icon selection, eight themes, splash timing, audio focus, frame pacing, quality, seeking, navigation, episode advancement, saved playback, and Plex sync.");
}

int main(int argc, char **argv) {
    assert(argc == 2);
    resume_test_path = argv[1];
    assert(!fopen(resume_test_path, "rb"));
    static struct pv_resume_store initial;
    const struct pv_item movie = {.id = "10", .title = "Fixture movie", .kind = PV_MOVIE};
    assert(pv_resume_put(&initial, fixture_server, &movie, NULL, 51));
    assert(pv_resume_save(resume_test_path, &initial) == 0);
    assert(atexit(verify_shutdown_save) == 0);  // Check after the app's atexit save.
    app_init();
    resume_on_startup();
    play_one_second(30, 1.0 / 30.0, 30);
    play_one_second(24, 1.0 / 30.0, 24);
#ifndef PLEXVIDEO_UPSTREAM
    play_one_second(30, 1.0 / 15.0, 15);
#endif
    foreground_loss();
    verify_seeking();
    prepare_player(1.0 / 30.0);
    show_volume();
    assert(mock_volume == 50 && !strcmp(volume_label, "Volume 50%"));
    app_event(EV_PV_VOLUME_UP);
    assert(mock_volume == 55 && !strcmp(volume_label, "Volume 55%"));
    app_event(EV_PV_VOLUME_DOWN);
    assert(mock_volume == 50 && !strcmp(volume_label, "Volume 50%"));
    for (unsigned press = 0; press < 21; ++press) app_event(EV_PV_VOLUME_DOWN);
    assert(mock_volume == 0 && !strcmp(volume_label, "Volume 0%"));
    for (unsigned press = 0; press < 51; ++press) app_event(EV_PV_VOLUME_UP);
    assert(mock_volume == 100 && !strcmp(volume_label, "Volume 100%") && stops == 0);
    browse_media();
    continue_watching();
    sync_continue_watching();
    atomic_store(&plex_online, 1);
    atomic_store(&plex_movie_seconds, 0);
    check_list(EV_PV_LIBRARIES, "Plex libraries", "Movies", 2, 0);
    check_list(EV_PV_PICK0, "Movies", "Fixture movie", 1, 1);
    open_selection(EV_PV_PICK0, "10", "Fixture movie");
    report_position(39);
    return 0;
}
