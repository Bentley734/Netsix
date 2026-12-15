// Plex Media Server's playback timeline. GPL-3.0-or-later.
#include "plex_timeline.h"
#include "plex_video.h"
#include "net.h"

#include <inttypes.h>
#include <stdio.h>

static int numeric_rating_id(const char *id) {
    if (!id || !*id) return 0;
    for (int i = 0; i < 40; ++i) {
        if (!id[i]) return 1;
        if (id[i] < '0' || id[i] > '9') return 0;
    }
    return 0;
}

int pv_plex_timeline(const struct pv_config *config, const char *rating_id,
                     enum pv_timeline_state state, int64_t position_ms, int64_t duration_ms) {
    static const char *const states[] = {
        [PV_TIMELINE_PLAYING] = "playing",
        [PV_TIMELINE_PAUSED] = "paused",
        [PV_TIMELINE_STOPPED] = "stopped",
    };
    if (!pv_usable_config(config)) return PV_CONFIG;
    if (!numeric_rating_id(rating_id) || (unsigned)state >= sizeof states / sizeof states[0] ||
        position_ms < 0 || duration_ms < 0) return PV_RESPONSE;
    if (duration_ms && position_ms > duration_ms) position_ms = duration_ms;

    char url[768];
    int n = snprintf(url, sizeof url, "%s/:/timeline?ratingKey=%s&key=%%2Flibrary%%2Fmetadata%%2F%s"
                     "&identifier=com.plexapp.plugins.library&state=%s&time=%" PRId64,
                     config->base, rating_id, rating_id, states[state], position_ms);
    if (n < 0 || (size_t)n >= sizeof url) return PV_CONFIG;
    if (duration_ms) {
        int extra = snprintf(url + n, sizeof url - (size_t)n, "&duration=%" PRId64, duration_ms);
        if (extra < 0 || (size_t)extra >= sizeof url - (size_t)n) return PV_CONFIG;
    }

    int status = net_post_status(url, config->headers);
    // Older Plex clients use GET on this same endpoint. A 405 guarantees
    // the POST was rejected before the fallback sends the playback update.
    if (status == 405) status = net_get_status(url, config->headers);
    if (status >= 200 && status < 300) return PV_OK;
    if (status == 401 || status == 403) return PV_AUTH;
    if (status < 0 || status == 408 || status == 429 || status >= 500) return PV_OFFLINE;
    return PV_RESPONSE;
}
