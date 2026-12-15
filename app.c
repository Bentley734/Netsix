// FruitBasket video browser and player. GPL-3.0-or-later.
#include "phone.h"
#include "app_gen.h"
#include "config.h"
#include "plex_timeline.h"
#include "plex_video.h"
#include "resume_store.h"
#include "video_player.h"
#include "volume.h"
#include "media_theme.h"
#include "media_focus.h"
#include "wallpaper_gen.h"
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { LIBRARY_PAGE, PLAYER_PAGE, SETTINGS_PAGE };
enum list_view { SOURCES, MOVIES, SHOWS, SEASONS, EPISODES, CONTINUE };
enum { ROWS = 4, CHECKPOINT_SECONDS = 15, TIMELINE_SECONDS = 10, TIMELINE_QUEUE_SIZE = 8 };
_Static_assert(PV_PAGE_SIZE == ROWS, "Plex request page must match the phone list");

struct list_location {
    enum list_view view;
    int offset, parent_index;
    struct pv_item parent;
};

struct list_path {
    unsigned depth;
    struct list_location levels[4];  // Libraries, shows, seasons, episodes.
};

static const char *const list_names[] = {
    [SOURCES] = "Plex libraries", [MOVIES] = "movies", [SHOWS] = "TV shows",
    [SEASONS] = "seasons", [EPISODES] = "episodes", [CONTINUE] = "Continue Watching",
};

static struct {
    pthread_t thread;
    atomic_int done;
    int busy, result, watch_result;
    struct list_path path;
    struct pv_config config;
    struct pv_page page;
    struct pv_watch_page watch;
} listing;
static struct list_path continue_target;
static int continue_waiting, using_plex_continue;
static struct pv_episode_position continue_positions[ROWS];
static struct list_path browse;
static struct pv_page catalog;
static struct pv_config server;
static struct pv_item selected;
static struct pv_episode_position episode_position;
static struct pv_resume_store resume_store;
static int start_offset, progress_active, checkpoint_seconds, resume_dirty;
static double save_retry_at;
static struct {
    pthread_t thread;
    atomic_int done;
    int busy, result;
    struct pv_resume_store snapshot;
} saving;
struct timeline_report {
    struct pv_config config;
    char id[40];
    enum pv_timeline_state state;
    int64_t position_ms, duration_ms;
    int finished;
};
static struct {
    pthread_t thread;
    atomic_int done;
    int busy, count, result;
    struct timeline_report pending[TIMELINE_QUEUE_SIZE], sending;
} reporting;
static enum pv_timeline_state last_report_state;
static int report_started, last_report_seconds;
enum next_episode_state { NEXT_UNCHECKED, NEXT_CHECKING, NEXT_READY, NEXT_END, NEXT_ERROR };
static enum next_episode_state next_state;
static unsigned episode_revision;
static struct pv_episode_next next_episode;
static struct {
    pthread_t thread;
    atomic_int done;
    unsigned revision;
    int busy, result;
    struct pv_config config;
    struct pv_episode_position position;
    struct pv_item current;
    struct pv_episode_next next;
} upcoming;
static const char *const style_names[] = {
    "iPhone", "iPhone Dark", "Liquid Glass", "Liquid Glass Dark",
    "Golden Hour", "Vice Pink", "Golden Hour Dark", "Vice Pink Dark"
};
static unsigned style = 7, icon;
static double splash_until, seek_at;
static unsigned volume = PV_VOLUME_DEFAULT;
static enum pv_quality quality = PV_QUALITY_HIGH;
static int page, opened, paused, start_pending, display_visible;
static unsigned picture_generation;
static double next_picture;
static char library_message[176] = "Connecting to Plex…";

#ifdef PLEXVIDEO_UPSTREAM
static int phone_video_supported(void) { return phone_live_picture_supported(); }
static int phone_video_visible(void) { return phone_live_picture_visible(); }
/* The decoder already caps frame publication at 30 fps using the source timestamps. */
static double phone_video_interval(void) { return 1.0 / 30.0; }
#endif

static int resume_seconds(void) {
    if (!selected.id[0]) return 0;
    if (selected.has_watch_state) return selected.resume_seconds;
    const struct pv_resume_entry *entry = pv_resume_find(&resume_store, server.base, selected.id);
    return entry ? entry->seconds : 0;
}

static void show_library(void) {
    if (page != LIBRARY_PAGE) return;
    const struct list_location *location = &browse.levels[browse.depth];
    int continuing = location->view == CONTINUE;
    int loading = listing.busy || continue_waiting;
    int seconds = loading ? 0 : resume_seconds();
    phone_text(4, continuing || !browse.depth ? list_names[location->view] : location->parent.title);
    // Keep the resume time in its own column even when the title is ellipsized.
    char timestamp[32] = " ";
    if (seconds > 0)
        snprintf(timestamp, sizeof timestamp, "%d:%02d:%02d",
                 seconds / 3600, seconds / 60 % 60, seconds % 60);
    phone_text(5, seconds > 0 ? selected.title : library_message);
    phone_text(9, timestamp);
    phone_int(0, loading ? 0 : catalog.count);
    phone_int(1, !loading && selected.id[0]);
    phone_int(2, browse.depth > 0);  // The player uses this slot for its video picture.
    // Single-screen apps reserve INT(3) for page focus.
    phone_text(6, seconds > 0 ? "Resume" : "Play");
    for (int i = 0; i < ROWS; ++i) {
        const struct pv_item *item = i < catalog.count ? &catalog.items[i] : NULL;
        const struct pv_resume_entry *entry = item && continuing && !using_plex_continue ?
            pv_resume_find(&resume_store, server.base, item->id) : NULL;
        const char *show = continuing && using_plex_continue ? continue_positions[i].show_title :
                           entry ? entry->position.show_title : "";
        if (item && show[0]) {
            char title[340];
            snprintf(title, sizeof title, "%s · %s", show, item->title);
            phone_text(i, title);
        } else {
            phone_text(i, item ? item->title : " ");
        }
    }
}

static void *fetch_list(void *unused) {
    (void)unused;
    const struct list_location *location = &listing.path.levels[listing.path.depth];
    const char *const paths[] = {PLEX_CONFIG_APP, PLEX_CONFIG, PLEX_CONFIG_SIXIFY,
                                 PLEX_CONFIG_PLEXIFY, PLEX_CONFIG_LEGACY, NULL};
    listing.result = pv_config_read(paths, &listing.config);
    if (!listing.result) {
        switch (location->view) {
        case SOURCES:
            listing.result = pv_video_libraries(&listing.config, location->offset, &listing.page);
            break;
        case MOVIES:
        case SHOWS:
            listing.result = pv_library_items(&listing.config, location->parent.id,
                                              location->view == MOVIES ? PV_MOVIE : PV_SHOW,
                                              location->offset, &listing.page);
            break;
        case SEASONS:
        case EPISODES:
            listing.result = pv_children(&listing.config, location->parent.id,
                                         location->view == SEASONS ? PV_SEASON : PV_EPISODE,
                                         location->offset, &listing.page);
            break;
        case CONTINUE:
            listing.watch_result = pv_plex_continue(&listing.config, location->offset, &listing.watch);
            if (!listing.watch_result && !listing.watch.page.count && location->offset) {
                // Playback elsewhere can remove the last row while this page is open.
                listing.path.levels[listing.path.depth].offset = 0;
                listing.watch_result = pv_plex_continue(&listing.config, 0, &listing.watch);
            }
            break;
        }
    }
    atomic_store_explicit(&listing.done, 1, memory_order_release);
    return NULL;
}

static void load_list(const struct list_path *target) {
    if (listing.busy) return;
    if (target->levels[target->depth].view == CONTINUE && (reporting.busy || reporting.count)) {
        continue_target = *target;
        continue_waiting = 1;
        snprintf(library_message, sizeof library_message, "Syncing with Plex…");
        show_library();
        return;
    }
    listing.path = *target;
    atomic_store_explicit(&listing.done, 0, memory_order_relaxed);
    if (pthread_create(&listing.thread, NULL, fetch_list, NULL)) {
        snprintf(library_message, sizeof library_message, "Could not start the Plex request. Try Refresh.");
    } else {
        listing.busy = 1;
        snprintf(library_message, sizeof library_message, "Loading %s…",
                 list_names[target->levels[target->depth].view]);
    }
    show_library();
}

static void show_catalog_count(const struct list_location *location) {
    if (location->view == CONTINUE && !using_plex_continue) {
        snprintf(library_message, sizeof library_message, "Showing progress saved on this PS5.");
    } else if (catalog.count) {
        snprintf(library_message, sizeof library_message, "%d–%d of %d", location->offset + 1,
                 location->offset + catalog.count, catalog.total);
    } else if (location->view == CONTINUE) {
        snprintf(library_message, sizeof library_message, "Nothing to resume yet.");
    } else {
        snprintf(library_message, sizeof library_message, "No %s found.", list_names[location->view]);
    }
}

static void update_continue_catalog(struct list_location *location) {
    pv_resume_page(&resume_store, server.base, location->offset, &catalog);
    if (location->offset && !catalog.count) {
        location->offset = catalog.total ? (catalog.total - 1) / ROWS * ROWS : 0;
        pv_resume_page(&resume_store, server.base, location->offset, &catalog);
    }
}

static void finish_list(void) {
    if (!listing.busy || !atomic_load_explicit(&listing.done, memory_order_acquire)) return;
    pthread_join(listing.thread, NULL);
    listing.busy = 0;
    if (!listing.result) {
        browse = listing.path;
        server = listing.config;
        struct list_location *location = &browse.levels[browse.depth];
        if (location->view == CONTINUE) {
            using_plex_continue = !listing.watch_result;
            if (using_plex_continue) {
                catalog = listing.watch.page;
                memcpy(continue_positions, listing.watch.positions, sizeof continue_positions);
            } else update_continue_catalog(location);
        } else catalog = listing.page;
        selected = (struct pv_item){0};
        episode_position = (struct pv_episode_position){0};
        show_catalog_count(location);
    } else {
        snprintf(library_message, sizeof library_message, "%s", pv_error_text(listing.result));
    }
    memset(&listing.config, 0, sizeof listing.config);
    show_library();
}

static void choose_item(int row) {
    struct list_path target = browse;
    const struct pv_item *item = &catalog.items[row];
    const struct list_location *location = &browse.levels[browse.depth];
    int index = location->offset + row;
    enum list_view next;
    switch (location->view) {
    case SOURCES:
        next = item->kind == PV_SHOW ? SHOWS : MOVIES;
        break;
    case SHOWS:
        next = SEASONS;
        break;
    case SEASONS:
        next = EPISODES;
        break;
    case MOVIES:
    case EPISODES:
    case CONTINUE:
        episode_position = (struct pv_episode_position){0};
        if (location->view == EPISODES) {
            const struct pv_item *show = &browse.levels[browse.depth - 1].parent;
            episode_position = (struct pv_episode_position){
                .season = location->parent, .season_index = location->parent_index, .episode_index = index,
            };
            snprintf(episode_position.show_id, sizeof episode_position.show_id, "%s", show->id);
            snprintf(episode_position.show_title, sizeof episode_position.show_title, "%s", show->title);
        } else if (location->view == CONTINUE) {
            if (using_plex_continue) {
                episode_position = continue_positions[row];
            } else {
                const struct pv_resume_entry *entry = pv_resume_find(&resume_store, server.base, item->id);
                if (!entry) return;
                episode_position = entry->position;
            }
        }
        selected = *item;
        if (location->view == CONTINUE && !using_plex_continue) selected.has_watch_state = 0;
        snprintf(library_message, sizeof library_message, "%s", selected.title);
        show_library();
        return;
    default:
        return;
    }
    target.levels[++target.depth] = (struct list_location){
        .view = next, .parent_index = index, .parent = *item,
    };
    load_list(&target);
}

static void library_event(int event) {
    static const int choices[ROWS] = { EV_PV_PICK0, EV_PV_PICK1, EV_PV_PICK2, EV_PV_PICK3 };
    struct list_path target = browse;
    struct list_location *location = &target.levels[target.depth];
    switch (event) {
    case EV_PV_LIBRARIES:
        load_list(&(struct list_path){0});
        break;
    case EV_PV_CONTINUE:
        load_list(&(struct list_path){
            .depth = 1, .levels = {[1] = {.view = CONTINUE}},
        });
        break;
    case EV_PV_BACK:
        if (target.depth) {
            --target.depth;
            load_list(&target);
        }
        break;
    case EV_PV_REFRESH:
        load_list(&target);
        break;
    case EV_PV_PREV:
        if (location->offset >= ROWS) {
            location->offset -= ROWS;
            load_list(&target);
        }
        break;
    case EV_PV_NEXT:
        if (catalog.total - location->offset > ROWS) {
            location->offset += ROWS;
            load_list(&target);
        }
        break;
    default:
        for (int i = 0; i < catalog.count; ++i) {
            if (event == choices[i]) {
                choose_item(i);
                break;
            }
        }
        break;
    }
}

static void reset_picture(void) {
    picture_generation = 0;
    next_picture = 0;
    phone_int(2, 0);
    phone_picture(PIC_DISPLAY, NULL, 0);
}

static void hide_player(void) {
    if (display_visible) reset_picture();
    display_visible = 0;
    video_pause(1);
    media_plex_active(0);
}

static void show_volume(void) {
    char label[32];
    snprintf(label, sizeof label, "Volume %u%%", volume);
    phone_text(0, label);
}

static void queue_playback(int seconds, const char *message) {
    paused = 0;
    start_pending = 1;
    seek_at = 0;
    start_offset = checkpoint_seconds = seconds;
    progress_active = 0;
    report_started = 0;
    reset_picture();
    phone_text(4, selected.title);
    phone_text(5, message);
}

static void set_selected_resume(int seconds) {
    selected.resume_seconds = seconds;
    selected.has_watch_state = 1;
    for (int i = 0; i < catalog.count; ++i) {
        if (strcmp(catalog.items[i].id, selected.id)) continue;
        catalog.items[i].resume_seconds = seconds;
        catalog.items[i].has_watch_state = 1;
        break;
    }
}

static void remove_progress(void) {
    if (pv_resume_remove(&resume_store, server.base, selected.id)) resume_dirty = 1;
    set_selected_resume(0);
}

static int same_report_item(const struct timeline_report *a, const struct timeline_report *b) {
    return !strcmp(a->id, b->id) && !strcmp(a->config.base, b->config.base) &&
           !strcmp(a->config.headers, b->config.headers);
}

static void queue_timeline(const struct video_status *status, enum pv_timeline_state state, int finished) {
    if (!status->has_position) return;
    int seconds = status->position_seconds;
    if (report_started && last_report_state == state &&
        (state != PV_TIMELINE_PLAYING || seconds - last_report_seconds < TIMELINE_SECONDS)) return;
    report_started = 1;
    last_report_state = state;
    last_report_seconds = seconds;
    struct timeline_report report = {
        .config = server, .position_ms = (int64_t)seconds * 1000, .duration_ms = selected.duration_ms,
        .state = state, .finished = finished,
    };
    snprintf(report.id, sizeof report.id, "%s", selected.id);
    if (reporting.count) {
        struct timeline_report *last = &reporting.pending[reporting.count - 1];
        if (last->state != PV_TIMELINE_STOPPED && same_report_item(last, &report)) {
            *last = report;
            return;
        }
    }
    if (reporting.count == TIMELINE_QUEUE_SIZE) {
        int discard = 0;
        while (discard < reporting.count && reporting.pending[discard].state == PV_TIMELINE_STOPPED)
            ++discard;
        if (discard == reporting.count) {
            if (state != PV_TIMELINE_STOPPED) return;
            discard = 0;
        }
        --reporting.count;
        memmove(reporting.pending + discard, reporting.pending + discard + 1,
                (size_t)(reporting.count - discard) * sizeof report);
    }
    reporting.pending[reporting.count++] = report;
}

static int send_timeline(const struct timeline_report *report) {
    int64_t duration_ms = report->duration_ms, position_ms = report->position_ms;
    if (duration_ms <= 0 && report->finished) {
        struct pv_item metadata;
        if (!pv_plex_watch_item(&report->config, report->id, &metadata)) duration_ms = metadata.duration_ms;
    }
    // The presentation clock is whole seconds. Use the duration at a normal EOF
    // close to the end, without marking a short or truncated stream as complete.
    if (duration_ms > 0 && (position_ms > duration_ms || (report->finished && duration_ms - position_ms <= 5000)))
        position_ms = duration_ms;
    return pv_plex_timeline(&report->config, report->id, report->state, position_ms, duration_ms);
}

static void take_timeline_report(void) {
    reporting.sending = reporting.pending[0];
    --reporting.count;
    memmove(reporting.pending, reporting.pending + 1, (size_t)reporting.count * sizeof reporting.sending);
    memset(&reporting.pending[reporting.count], 0, sizeof reporting.sending);
}

static void *send_timeline_report(void *unused) {
    (void)unused;
    reporting.result = send_timeline(&reporting.sending);
    atomic_store_explicit(&reporting.done, 1, memory_order_release);
    return NULL;
}

static void finish_timeline_report(void) {
    pthread_join(reporting.thread, NULL);
    reporting.busy = 0;
    if (reporting.result) phone_log("Plex playback progress could not be synced");
    memset(&reporting.sending, 0, sizeof reporting.sending);
}

static void update_timeline(void) {
    if (reporting.busy) {
        if (!atomic_load_explicit(&reporting.done, memory_order_acquire)) return;
        finish_timeline_report();
    }
    if (reporting.count) {
        take_timeline_report();
        atomic_store_explicit(&reporting.done, 0, memory_order_relaxed);
        if (!pthread_create(&reporting.thread, NULL, send_timeline_report, NULL)) reporting.busy = 1;
        else memset(&reporting.sending, 0, sizeof reporting.sending);
    }
    if (continue_waiting && !reporting.busy && !reporting.count && !listing.busy && page == LIBRARY_PAGE) {
        continue_waiting = 0;
        load_list(&continue_target);
    }
}

static void remember_progress(const struct video_status *status, enum pv_timeline_state state, int force) {
    if (!progress_active) return;
    if (status->state == VIDEO_EOF) {
        queue_timeline(status, PV_TIMELINE_STOPPED, 1);
        progress_active = 0;
        remove_progress();
        return;
    }
    if (status->state == VIDEO_FAILED) {
        state = PV_TIMELINE_STOPPED;
        force = 1;
    }
    queue_timeline(status, state, 0);
    if (checkpoint_seconds == -1 && status->has_position) {
        force = 1;
        if (!status->position_seconds) remove_progress();
    }
    if (status->has_position && status->position_seconds > checkpoint_seconds &&
        (force || status->position_seconds - checkpoint_seconds >= CHECKPOINT_SECONDS)) {
        checkpoint_seconds = status->position_seconds;
        const struct pv_episode_position *position = selected.kind == PV_EPISODE ? &episode_position : NULL;
        if (pv_resume_put(&resume_store, server.base, &selected, position, checkpoint_seconds)) resume_dirty = 1;
        set_selected_resume(checkpoint_seconds);
    }
    if (state == PV_TIMELINE_STOPPED) progress_active = 0;
}

static void remember_current_position(enum pv_timeline_state state) {
    if (!progress_active) return;
    struct video_status status;
    video_status(&status);
    remember_progress(&status, state, 1);
}

static void *save_resume_snapshot(void *unused) {
    (void)unused;
    saving.result = pv_resume_save(PV_RESUME_PATH, &saving.snapshot);
    atomic_store_explicit(&saving.done, 1, memory_order_release);
    return NULL;
}

static void update_resume_file(double now) {
    if (saving.busy) {
        if (!atomic_load_explicit(&saving.done, memory_order_acquire)) return;
        pthread_join(saving.thread, NULL);
        saving.busy = 0;
        if (saving.result) {
            phone_log("Could not save Continue Watching");
            resume_dirty = 1;
            save_retry_at = now + CHECKPOINT_SECONDS;
        }
    }
    if (!resume_dirty || now < save_retry_at) return;
    saving.snapshot = resume_store;
    atomic_store_explicit(&saving.done, 0, memory_order_relaxed);
    if (pthread_create(&saving.thread, NULL, save_resume_snapshot, NULL)) {
        save_retry_at = now + CHECKPOINT_SECONDS;
    } else {
        saving.busy = 1;
        resume_dirty = 0;
    }
}

static void reset_next_episode(void) {
    ++episode_revision;
    next_state = NEXT_UNCHECKED;
    phone_int(0, 0);
}

static void *fetch_next_episode(void *unused) {
    (void)unused;
    upcoming.result = pv_next_episode(&upcoming.config, &upcoming.position, &upcoming.current,
                                      &upcoming.next);
    atomic_store_explicit(&upcoming.done, 1, memory_order_release);
    return NULL;
}

static void find_next_episode(void) {
    if (next_state != NEXT_UNCHECKED || upcoming.busy) return;
    upcoming.revision = episode_revision;
    upcoming.config = server;
    upcoming.position = episode_position;
    upcoming.current = selected;
    atomic_store_explicit(&upcoming.done, 0, memory_order_relaxed);
    if (pthread_create(&upcoming.thread, NULL, fetch_next_episode, NULL)) {
        memset(&upcoming.config, 0, sizeof upcoming.config);
        next_state = NEXT_ERROR;
    } else {
        upcoming.busy = 1;
        next_state = NEXT_CHECKING;
    }
}

static void finish_next_episode(void) {
    if (!upcoming.busy || !atomic_load_explicit(&upcoming.done, memory_order_acquire)) return;
    pthread_join(upcoming.thread, NULL);
    upcoming.busy = 0;
    memset(&upcoming.config, 0, sizeof upcoming.config);
    if (upcoming.revision != episode_revision) return;
    next_episode = upcoming.next;
    next_state = upcoming.result ? NEXT_ERROR : next_episode.episode.id[0] ? NEXT_READY : NEXT_END;
}

static void play_next_episode(void) {
    remember_current_position(PV_TIMELINE_STOPPED);
    selected = next_episode.episode;
    episode_position = next_episode.position;
    struct list_location *current = &browse.levels[browse.depth];
    if (current->view == EPISODES) {
        catalog = next_episode.page;
        current->parent = episode_position.season;
        current->parent_index = episode_position.season_index;
        current->offset = episode_position.episode_index / ROWS * ROWS;
        browse.levels[browse.depth - 1].offset = episode_position.season_index / ROWS * ROWS;
    }
    snprintf(library_message, sizeof library_message, "%s", selected.title);
    reset_next_episode();
    video_stop();
    queue_playback(resume_seconds(), "Opening next episode…");
}

// Seeking uses a new Plex transcode. Merge quick presses so a 30-second
// jump opens one stream, and keep the original checkpoint until a real frame.
static void seek_seconds(int step) {
    if (!phone_video_visible() || !selected.id[0]) return;
    int current;
    if (start_pending) {
        if (!seek_at) return;
        current = start_offset;
    } else {
        struct video_status status;
        video_status(&status);
        if (!status.has_position || (status.state != VIDEO_PLAYING && status.state != VIDEO_PAUSED))
            return;
        current = status.position_seconds;
    }
    int64_t target = (int64_t)current + step;
    if (target < 0) target = 0;
    if (target >= 48 * 60 * 60) target = 48 * 60 * 60 - 1;
    if (selected.duration_ms > 0 && target * 1000 >= selected.duration_ms)
        target = (selected.duration_ms - 1) / 1000;
    if (target == current) return;
    if (!start_pending) {
        remember_current_position(PV_TIMELINE_STOPPED);
        video_stop();
    }
    int seconds = (int)target;
    int was_paused = paused;
    char message[64];
    snprintf(message, sizeof message, "Seeking to %d:%02d:%02d",
             seconds / 3600, seconds / 60 % 60, seconds % 60);
    queue_playback(seconds, message);
    paused = was_paused;
    seek_at = phone_now() + 0.25;
}

static void show_player(double now) {
    struct video_status status;
    video_status(&status);
    phone_int(1, paused);
    if (!selected.id[0] || listing.busy) {
        hide_player();
        phone_text(5, "Choose a movie or episode in the library.");
        return;
    }
    if (!phone_video_supported()) {
        if (display_visible) remember_progress(&status, PV_TIMELINE_PAUSED, 1);
        hide_player();
        phone_text(5, "Netsix needs FruitBasket's live-picture support.");
        return;
    }
    if (!phone_video_visible()) {
        if (display_visible) remember_progress(&status, PV_TIMELINE_PAUSED, 1);
        hide_player();
        return;
    }
    display_visible = 1;
    media_plex_active(!paused && (start_pending || status.state == VIDEO_OPENING ||
                                status.state == VIDEO_PLAYING || status.state == VIDEO_PAUSED));
    if (start_pending && seek_at && now < seek_at) return;
    if (start_pending && status.state != VIDEO_STOPPING) {
        if (video_start_at(&server, selected.id, start_offset)) {
            video_status(&status);
            start_pending = status.state != VIDEO_FAILED;
            if (!start_pending) media_plex_active(0);
            phone_text(5, start_pending ? "Finishing the previous Plex session…" : status.message);
        } else {
            start_pending = 0;
            progress_active = 1;
            if (seek_at) {
                seek_at = 0;
                checkpoint_seconds = -1;
                if (paused) video_pause(1);
            }
            phone_text(5, start_offset ? "Resuming Plex stream…" : "Opening Plex stream…");
        }
        return;
    }
    if (start_pending) {
        phone_text(5, "Finishing the previous Plex session…");
        return;
    }
    remember_progress(&status, paused ? PV_TIMELINE_PAUSED : PV_TIMELINE_PLAYING, 0);
    const char *message = status.message;
    if (selected.kind == PV_EPISODE && episode_position.show_id[0]) {
        if (status.state == VIDEO_PLAYING || status.state == VIDEO_PAUSED || status.state == VIDEO_EOF)
            find_next_episode();
        phone_int(0, next_state == NEXT_READY);
        if (!paused && status.state == VIDEO_EOF) {
            if (next_state == NEXT_READY) {
                play_next_episode();
                return;
            }
            if (next_state == NEXT_END) message = "No more episodes";
            else if (next_state == NEXT_ERROR) message = "Could not load the next episode";
            else message = "Finding the next episode…";
        }
    }
    video_pause(paused);
    video_audio_tick();
    phone_text(5, paused && status.state != VIDEO_FAILED ? "Paused" :
               message[0] ? message : "Playing");
    double interval = phone_video_interval();
    double remaining = next_picture - now;
    /* The decoder already publishes at up to 30 fps. A separate 30 Hz
     * deadline here could drop ready frames just before the client's send. */
    int legacy_rate = interval > 1.0 / 30.0 + 0.000001;
    if (legacy_rate && remaining > 0 && remaining <= interval) return;
    static uint8_t bc7[VIDEO_BC7_BYTES];
    if (video_frame(&picture_generation, bc7)) {
        if (!phone_picture(PIC_DISPLAY, bc7, sizeof bc7)) phone_int(2, 1);
        if (legacy_rate)
            next_picture = remaining <= 0 && remaining >= -interval ?
                           next_picture + interval : now + interval;
    }
}

static void shutdown_app(void) {
    remember_current_position(PV_TIMELINE_STOPPED);
    video_shutdown();
    media_plex_active(0);
    if (reporting.busy) finish_timeline_report();
    while (reporting.count) {
        take_timeline_report();
        if (send_timeline(&reporting.sending)) phone_log("Plex playback progress could not be synced");
        memset(&reporting.sending, 0, sizeof reporting.sending);
    }
    if (saving.busy) {
        pthread_join(saving.thread, NULL);
        if (saving.result) resume_dirty = 1;
    }
    if (resume_dirty && pv_resume_save(PV_RESUME_PATH, &resume_store))
        phone_log("Could not save Continue Watching during shutdown");
    if (listing.busy) pthread_join(listing.thread, NULL);
    if (upcoming.busy) pthread_join(upcoming.thread, NULL);
    memset(&upcoming.config, 0, sizeof upcoming.config);
    memset(&server, 0, sizeof server);
}

static unsigned preference(const char *name, unsigned fallback, unsigned max) {
    unsigned value = (unsigned)phone_pref_int(name, (int)fallback);
    return value <= max ? value : fallback;
}

static void apply_theme(void) {
    media_apply(style, icon);
    phone_picture(PIC_WALLPAPER, wallpaper[style], sizeof wallpaper[style]);
    phone_int(5, (int)icon);
    phone_int(6, (int)style);
}

static void show_settings(void) {
    char text[32];
    phone_text(6, style_names[style]);
    phone_text(7, quality == PV_QUALITY_HIGH ? "High" : "Standard");
    snprintf(text, sizeof text, "%u%%", volume);
    phone_text(8, text);
}

static void change_volume(int step) {
    int next = (int)volume + step * (int)PV_VOLUME_STEP;
    volume = next < 0 ? 0 : next > (int)PV_VOLUME_MAX ? PV_VOLUME_MAX : (unsigned)next;
    video_set_volume(volume);
    phone_pref_set_int("volume", (int)volume);
}

static void settings_event(int event) {
    int step = PHONE_EV_IS_LEFT(event) ? -1 : 1;
    switch (step < 0 ? event & ~PHONE_EV_LEFT : event) {
    case EV_PV_STYLE:
        style = ((int)style + 8 + step) % 8;
        phone_pref_set_int("theme", (int)style);
        apply_theme();
        break;
    case EV_PV_ICON:
        icon = ((int)icon + 9 + step) % 9;
        phone_pref_set_int("icon", (int)icon);
        apply_theme();
        break;
    case EV_PV_QUALITY:
        quality = quality == PV_QUALITY_HIGH ? PV_QUALITY_STANDARD : PV_QUALITY_HIGH;
        video_set_quality(quality);
        phone_pref_set_int("quality", quality);
        break;
    case EV_PV_VOLUME:
        change_volume(step);
        break;
    default:
        return;
    }
    show_settings();
}

void app_init(void) {
    style = preference("theme", 7, 7);
    icon = preference("icon", 0, 8);
    volume = preference("volume", PV_VOLUME_DEFAULT, PV_VOLUME_MAX);
    quality = (enum pv_quality)preference("quality", PV_QUALITY_HIGH, PV_QUALITY_HIGH);
    apply_theme();
    phone_int(4, 1);
    video_set_volume(volume);
    if (pv_resume_load(PV_RESUME_PATH, &resume_store))
        phone_log("Could not load Continue Watching");
    video_set_quality(quality);
    atexit(shutdown_app);
    show_library();
}

void app_tick(double now) {
    if (splash_until > 0 && now >= splash_until) {
        splash_until = 0;
        phone_int(4, 0);
    }
    finish_list();
    finish_next_episode();
    if (page == PLAYER_PAGE) show_player(now);
    update_timeline();
    update_resume_file(now);
}

void app_event(int event) {
    if (event == PHONE_EV_SHOWN) {
        splash_until = phone_now() + 1.0;
        phone_int(4, 1);
        if (!opened) { opened = 1; load_list(&(struct list_path){0}); }
        return;
    }
    int hidden = event == PHONE_EV_HIDDEN || event == PHONE_EV_GAME;
    if (hidden || event == PHONE_EV_PAGE(LIBRARY_PAGE)) {
        int refresh_continue = 0;
        if (page == PLAYER_PAGE) {
            remember_current_position(PV_TIMELINE_STOPPED);
            progress_active = 0;
            media_plex_active(0);
            reset_next_episode();
            video_stop();
            reset_picture();
            display_visible = 0;
            start_pending = 0;
            seek_at = 0;
            struct list_location *location = &browse.levels[browse.depth];
            if (location->view == CONTINUE) {
                selected = (struct pv_item){0};
                episode_position = (struct pv_episode_position){0};
                refresh_continue = 1;
            }
        }
        page = LIBRARY_PAGE;
        if (hidden) {
            splash_until = 0;
            phone_int(4, 1);
            if (refresh_continue) opened = 0;
        } else if (!opened) { opened = 1; load_list(&(struct list_path){0}); }
        else if (refresh_continue) load_list(&browse);
        show_library();
    } else if (event == PHONE_EV_PAGE(SETTINGS_PAGE) && page != PLAYER_PAGE) {
        page = SETTINGS_PAGE;
        show_settings();
    } else if (page == SETTINGS_PAGE) {
        settings_event(event);
    } else if (event == PHONE_EV_PAGE(PLAYER_PAGE) && page != PLAYER_PAGE) {
        int seconds = resume_seconds();
        page = PLAYER_PAGE;
        reset_next_episode();
        queue_playback(seconds, "Connecting to Plex…");
        show_volume();
    } else if (page == PLAYER_PAGE) {
        if (event == EV_PV_TOGGLE && !start_pending) {
            paused = !paused;
            video_pause(paused);
            if (paused) {
                media_plex_active(0);
                remember_current_position(PV_TIMELINE_PAUSED);
            }
        }
        if (event == EV_PV_VOLUME_DOWN || event == EV_PV_VOLUME_UP) {
            change_volume(event == EV_PV_VOLUME_DOWN ? -1 : 1);
            show_volume();
        }
        if (event == EV_PV_REWIND || event == EV_PV_FORWARD)
            seek_seconds(event == EV_PV_REWIND ? -10 : 10);
        if (event == EV_PV_RESTART) {
            if (next_state == NEXT_ERROR) reset_next_episode();
            remember_current_position(PV_TIMELINE_STOPPED);
            remove_progress();
            video_stop();
            queue_playback(0, "Opening Plex stream…");
        }
        if (event == EV_PV_NEXT_EPISODE && !start_pending && next_state == NEXT_READY &&
            phone_video_visible()) play_next_episode();
    } else if (!listing.busy && !continue_waiting) library_event(event);
}
