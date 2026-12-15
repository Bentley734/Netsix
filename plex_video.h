// Plex Media Server client for the FruitBasket video app. GPL-3.0-or-later.
#ifndef PLEX_VIDEO_H
#define PLEX_VIDEO_H

#include <stdint.h>

#define PV_PAGE_SIZE 4

enum pv_error {
    PV_OK = 0, PV_CONFIG = -1, PV_AUTH = -2, PV_OFFLINE = -3,
    PV_RESPONSE = -4, PV_TRANSCODE = -5
};

struct pv_config {
    char base[384];
    char headers[4096];     // Contains the token. Never log it.
};

enum pv_item_kind { PV_MOVIE, PV_SHOW, PV_SEASON, PV_EPISODE };

struct pv_item {
    char id[40];
    char title[160];
    enum pv_item_kind kind;
    int resume_seconds;
    int has_watch_state;
    int64_t duration_ms;
};

struct pv_page {
    int count, total;
    struct pv_item items[PV_PAGE_SIZE];
};

struct pv_episode_position {
    char show_id[40];
    char show_title[160];
    struct pv_item season;
    int season_index, episode_index;
};

struct pv_episode_next {
    struct pv_episode_position position;
    struct pv_page page;
    struct pv_item episode;
};

struct pv_watch_page {
    struct pv_page page;
    struct pv_episode_position positions[PV_PAGE_SIZE];
};

struct pv_video_request {
    char url[2048];
    char headers[4096];      // Contains the token. Never log it.
    char session[40];
    char stop_url[1024];
};

// Read the current Plexify config, with a fallback only when it is absent.
int pv_config_read(const char *const paths[], struct pv_config *config);
int pv_usable_config(const struct pv_config *config);
int pv_video_libraries(const struct pv_config *config, int offset, struct pv_page *page);
int pv_library_items(const struct pv_config *config, const char *library_id, enum pv_item_kind kind,
                     int offset, struct pv_page *page);
int pv_children(const struct pv_config *config, const char *parent_id, enum pv_item_kind kind,
                int offset, struct pv_page *page);
int pv_plex_continue(const struct pv_config *config, int offset, struct pv_watch_page *page);
int pv_plex_watch_item(const struct pv_config *config, const char *id, struct pv_item *item);
// Resolve the next episode in Plex order, including across seasons. A successful
// result with an empty episode ID means the show has ended.
int pv_next_episode(const struct pv_config *config, const struct pv_episode_position *current,
                    const struct pv_item *current_episode, struct pv_episode_next *next);
// Negotiate the file and populate an immutable request for the decoder's worker.
enum pv_quality { PV_QUALITY_STANDARD, PV_QUALITY_HIGH };

int pv_video_prepare(const struct pv_config *config, const char *video_id,
                     struct pv_video_request *request);
int pv_video_prepare_at(const struct pv_config *config, const char *video_id, int seconds,
                        struct pv_video_request *request);
int pv_video_prepare_quality(const struct pv_config *config, const char *video_id, int seconds,
                             enum pv_quality quality, struct pv_video_request *request);
// Best effort. Run after closing the stream and away from the phone thread.
void pv_video_stop_session(const struct pv_video_request *request);
const char *pv_error_text(int error);

#endif
