// Exercise the exact SDK handoff without a console or network.
#include <assert.h>
#include <stdio.h>
#include "tv_output.h"

static int opens, writes, closes, unavailable;
static int16_t latest;
int phone_audio_open(unsigned flags) {
    assert(flags == (PHONE_AUDIO_TV | PHONE_AUDIO_APP_SHOWN));
    if (unavailable) return -1;
    ++opens;
    return 23;
}
int phone_audio_write(int h, const int16_t *pcm, unsigned frames) {
    assert(h == 23 && frames == 512 && pcm[0] == -pcm[1]);
    latest = pcm[0];
    ++writes;
    return (int)frames;
}
int phone_audio_close(int h) { assert(h == 23); return ++closes, 0; }

int main(void) {
    struct tv_output audio = {0};
    int16_t block[2 * PCM_FRAMES] = {20000, -20000};
    assert(PCM_RATE == 48000 && PV_VOLUME_DEFAULT == 50);
    assert(pv_scale_pcm(INT16_MIN, 50) == -16384 && pv_scale_pcm(INT16_MAX, 100) == INT16_MAX);
    tv_queue(&audio, block, 0);
    assert(tv_send(&audio, 4000, PV_VOLUME_DEFAULT) == 512);
    assert(latest == 10000 && writes == 1 && opens == 1);
    for (int n = 1; n <= 3; ++n) tv_queue(&audio, block, n * 10667);
    assert(tv_send(&audio, 33000, 100) == 1024 && writes == 3 && latest == 20000);
    tv_queue(&audio, block, 42000);
    assert(!tv_send(&audio, 92000, 50) && writes == 3);
    tv_queue(&audio, block, 92000);
    tv_close(&audio);
    assert(!tv_send(&audio, 92000, 100) && writes == 3 && closes == 1);
    unavailable = 1;
    tv_queue(&audio, block, 93000);
    assert(tv_send(&audio, 94000, 100) < 0 && writes == 3 && !audio.count);
    unavailable = 0;
    tv_queue(&audio, block, 103000);
    assert(tv_send(&audio, 105000, 0) == 512 && !latest && writes == 4);
    tv_close(&audio);
    assert(opens == 2 && closes == 2);
    puts("Verified TV mixer pacing, stale block drop, volume, pause flushing and service recovery.");
}
