// Local PlexVideo playback checkpoints. GPL-3.0-or-later.
#pragma once

#include "plex_video.h"

#define PV_RESUME_LIMIT 64

struct pv_resume_entry {
    char server[384];
    struct pv_item item;
    struct pv_episode_position position;
    int seconds;
};

struct pv_resume_store {
    int count;
    struct pv_resume_entry entries[PV_RESUME_LIMIT];
};

// Zero means success. A missing file loads as an empty store.
int pv_resume_load(const char *path, struct pv_resume_store *store);
int pv_resume_save(const char *path, const struct pv_resume_store *store);

const struct pv_resume_entry *pv_resume_find(const struct pv_resume_store *store,
                                             const char *server, const char *id);
// Returns one when the store changed. A movie may have a null episode position.
int pv_resume_put(struct pv_resume_store *store, const char *server, const struct pv_item *item,
                  const struct pv_episode_position *position, int seconds);
int pv_resume_remove(struct pv_resume_store *store, const char *server, const char *id);

void pv_resume_page(const struct pv_resume_store *store, const char *server, int offset,
                    struct pv_page *page);
