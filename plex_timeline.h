// Report live Plex Video playback to Plex Media Server. GPL-3.0-or-later.
#pragma once

#include <stdint.h>

struct pv_config;

enum pv_timeline_state {
    PV_TIMELINE_PLAYING,
    PV_TIMELINE_PAUSED,
    PV_TIMELINE_STOPPED
};

// Reports observed playback in milliseconds. A zero duration is unknown.
// Synchronous HTTP. Run off the app and decoder threads.
int pv_plex_timeline(const struct pv_config *config, const char *rating_id,
                     enum pv_timeline_state state, int64_t position_ms, int64_t duration_ms);
