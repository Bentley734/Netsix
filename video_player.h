// PlexVideo's asynchronous decode worker. GPL-3.0-or-later.
#pragma once

#include <stdint.h>
#include "plex_video.h"

#define VIDEO_WIDTH 256
#define VIDEO_HEIGHT 256
#define VIDEO_RGBA_BYTES (VIDEO_WIDTH * VIDEO_HEIGHT * 4)
#define VIDEO_BC7_BYTES (VIDEO_WIDTH * VIDEO_HEIGHT)

enum video_state {
    VIDEO_IDLE,
    VIDEO_OPENING,
    VIDEO_PLAYING,
    VIDEO_PAUSED,
    VIDEO_EOF,
    VIDEO_FAILED,
    VIDEO_STOPPING
};

struct video_status {
    enum video_state state;
    int audio_available;
    char message[128];
    // Playback position in the original title, updated at video presentation.
    int position_seconds;
    int has_position;
};

// Start, stop, and shutdown are called by the UI thread. Start copies the
// configuration and returns immediately. A prior stop may still be draining I/O.
int video_start(const struct pv_config *config, const char *movie_id);
int video_start_at(const struct pv_config *config, const char *movie_id, int seconds);
void video_pause(int paused);
void video_audio_tick(void);
void video_set_volume(unsigned volume);
// Applies when the next stream starts.
void video_set_quality(enum pv_quality quality);
void video_stop(void);
void video_shutdown(void);
void video_status(struct video_status *out);

// Copy the newest presentation-ready BC7 frame. Initialize generation to zero
// to get the first frame. Zero return leaves the buffer and generation alone.
int video_frame(unsigned *generation, uint8_t bc7[VIDEO_BC7_BYTES]);
