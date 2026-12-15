// A two-block handoff between the PTS scheduler and the FruitBasket UI thread.
#pragma once
#include <stdint.h>
#include <string.h>
#include "phone.h"
#include "volume.h"

#define PCM_RATE 48000
#define PCM_FRAMES 512
#define AUDIO_LEAD_US 22000  // ~20 ms speaker queue plus half a live app tick.

struct tv_block {
    int64_t due;
    int16_t pcm[2 * PCM_FRAMES];
};

struct tv_output {
    int handle, count;
    struct tv_block pending[2];
};

// Called by the timing worker with player.lock held. Never catch up by
// overfilling the host's small queue if the app missed its live ticks.
static inline void tv_queue(struct tv_output *out, const int16_t *samples, int64_t due) {
    if (out->count == 2) {
        out->pending[0] = out->pending[1];
        --out->count;
    }
    struct tv_block *block = &out->pending[out->count++];
    block->due = due;
    memcpy(block->pcm, samples, sizeof block->pcm);
}

// The SDK owns the registration socket. Only app_tick and app_event can
// open/close it or write to it, including when another app takes focus.
static inline void tv_close(struct tv_output *out) {
    if (out->handle > 0) phone_audio_close(out->handle);
    out->handle = out->count = 0;
}

static inline int tv_send(struct tv_output *out, int64_t now, unsigned volume) {
    int sent = 0;
    for (int i = 0; i < out->count; ++i) {
        struct tv_block *b = &out->pending[i];
        if (now - b->due > AUDIO_LEAD_US) continue;
        if (out->handle <= 0) out->handle = phone_audio_open(PHONE_AUDIO_TV | PHONE_AUDIO_APP_SHOWN);
        if (out->handle <= 0) { sent = -1; break; }
        if (volume != 100) {
            for (unsigned j = 0; j < PCM_FRAMES * 2; ++j)
                b->pcm[j] = pv_scale_pcm(b->pcm[j], volume);
        }
        int n = phone_audio_write(out->handle, b->pcm, PCM_FRAMES);
        if (n < 0) { tv_close(out); sent = -1; break; }
        sent += n;
    }
    out->count = 0;
    return sent;
}
