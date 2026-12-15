// PlexVideo's software decoder and PCM output. GPL-3.0-or-later.
#define _POSIX_C_SOURCE 200809L
#include "video_player.h"
#include "frame.h"
#include "net.h"
#include "phone.h"
#include "tv_output.h"

#include <errno.h>
#include <limits.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/avutil.h>
#include <libavutil/channel_layout.h>
#include <libavutil/mem.h>
#include <libswresample/swresample.h>
#include <libswscale/swscale.h>

#define MAX_VIDEO_WIDTH 1024
#define MAX_VIDEO_HEIGHT 768
#define MAX_PACKET_BYTES (2 * 1024 * 1024)
#define MAX_MEDIA_US (INT64_C(48) * 60 * 60 * 1000000)
#define TIME_BASE_US (AVRational){1, 1000000}
#define VIDEO_FPS 30
#define VIDEO_INTERVAL_US (1000000 / VIDEO_FPS)
#define VIDEO_TIMESTAMP_TOLERANCE_US 1000
#define VIDEO_DECODE_LEAD_US 200000
#define VIDEO_QUEUE 8
#define PCM_QUEUE 32
#define PCM_MAX_CONVERT 8192

struct pcm_block {
    int64_t pts;
    int16_t samples[PCM_FRAMES * 2];
};

struct video_picture {
    int64_t pts;
    uint8_t rgba[VIDEO_RGBA_BYTES];
};

struct decoding {
    net_stream *stream;
    AVFormatContext *format;
    AVIOContext *io;
    AVCodecContext *video, *audio;
    AVPacket *packet;
    AVFrame *frame;
    struct SwsContext *scale;
    int scale_flags;
    SwrContext *resample;
    int audio_format, audio_rate;
    AVChannelLayout audio_layout;
    int video_index, audio_index;
    int64_t next_video_pts, next_audio_pts, pending_pts;
    int64_t sample_origin, sample_slot, last_published_us;
    uint8_t rgba[VIDEO_RGBA_BYTES];
    uint8_t scaled[(VIDEO_WIDTH + 16) * VIDEO_HEIGHT * 4];
    int16_t converted[PCM_MAX_CONVERT * 2];
    int16_t pending[PCM_FRAMES * 2];
    unsigned pending_count;
    struct pcm_block queue[PCM_QUEUE];
    unsigned audio_head, audio_count;
    pthread_t audio_thread;
    int audio_started, audio_failed, audio_end;
    const char *audio_problem;
    struct video_picture pictures[VIDEO_QUEUE];
    uint8_t encoded_picture[VIDEO_BC7_BYTES];
    unsigned picture_head, picture_count;
    pthread_t video_thread;
    int video_started, video_end, video_failed, abandon;
};

static struct {
    pthread_mutex_t lock;
    pthread_cond_t changed;
    pthread_t thread;
    int thread_valid, finished, paused;
    unsigned generation;
    int have_frame;
    int64_t wall_origin, media_origin, paused_at;
    uint8_t bc7[VIDEO_BC7_BYTES];
    struct video_status status;
    struct pv_config config;
    struct tv_output tv;
    int audio_finished;
    char movie_id[40];
    int start_seconds;
    enum pv_quality quality;
} player = { .lock = PTHREAD_MUTEX_INITIALIZER, .changed = PTHREAD_COND_INITIALIZER };

static atomic_int stopping;
static atomic_uint movie_volume = PV_VOLUME_DEFAULT;
static atomic_int preferred_quality = PV_QUALITY_STANDARD;

static int64_t clock_us(void) {
    struct timespec t;
    if (clock_gettime(CLOCK_MONOTONIC, &t)) return 0;
    return (int64_t)t.tv_sec * 1000000 + t.tv_nsec / 1000;
}

static int cancelled(void *unused) {
    (void)unused;
    return atomic_load_explicit(&stopping, memory_order_relaxed);
}

static void clock_start(int64_t pts) {
    pthread_mutex_lock(&player.lock);
    if (!player.wall_origin) {
        player.media_origin = pts;
        player.wall_origin = clock_us() + 180000;
        if (player.paused) player.paused_at = clock_us();
    }
    pthread_mutex_unlock(&player.lock);
}

static int wait_for_pts_until(int64_t pts, int64_t *lateness, const int *abandon) {
    for (;;) {
        pthread_mutex_lock(&player.lock);
        while (player.paused && !cancelled(NULL) && !(abandon && *abandon))
            pthread_cond_wait(&player.changed, &player.lock);
        int stop = cancelled(NULL) || (abandon && *abandon);
        int64_t remaining = player.wall_origin + pts - player.media_origin - clock_us();
        pthread_mutex_unlock(&player.lock);
        if (stop) return -1;
        // A broken timestamp must not hold the decoder for minutes at a time.
        if (remaining > 2500000) return -1;
        if (remaining <= 0) {
            if (lateness) *lateness = -remaining;
            return 0;
        }
        if (remaining > 10000) remaining = 10000;
        struct timespec delay = {0, (long)remaining * 1000};
        nanosleep(&delay, NULL);
    }
}

static int wait_for_pts(int64_t pts, int64_t *lateness) {
    return wait_for_pts_until(pts, lateness, NULL);
}

static int stream_read(void *opaque, uint8_t *buffer, int size) {
    if (cancelled(NULL)) return AVERROR_EXIT;
    long count = net_read(opaque, buffer, (size_t)size);
    if (count < 0) return AVERROR(EIO);
    if (!count) return AVERROR_EOF;
    return (int)count;
}

static AVCodecContext *open_codec(AVStream *stream, enum AVCodecID codec_id) {
    if (stream->codecpar->codec_id != codec_id) return NULL;
    const AVCodec *codec = avcodec_find_decoder(codec_id);
    if (!codec) return NULL;
    AVCodecContext *context = avcodec_alloc_context3(codec);
    if (!context) return NULL;
    if (avcodec_parameters_to_context(context, stream->codecpar) < 0) {
        avcodec_free_context(&context);
        return NULL;
    }
    context->pkt_timebase = stream->time_base;
    context->thread_count = 1;
    if (codec_id == AV_CODEC_ID_H264)
        context->max_pixels = MAX_VIDEO_WIDTH * MAX_VIDEO_HEIGHT;
    if (avcodec_open2(context, codec, NULL) < 0) avcodec_free_context(&context);
    return context;
}

static AVCodecContext *open_audio_track(struct decoding *decode) {
    for (int preferred = 1; preferred >= 0; --preferred) {
        for (unsigned i = 0; i < decode->format->nb_streams; ++i) {
            AVStream *stream = decode->format->streams[i];
            const AVCodecParameters *par = stream->codecpar;
            if (par->codec_type != AVMEDIA_TYPE_AUDIO ||
                !!(stream->disposition & AV_DISPOSITION_DEFAULT) != preferred ||
                par->ch_layout.nb_channels < 0 || par->ch_layout.nb_channels > 8 ||
                (par->sample_rate && (par->sample_rate < 8000 || par->sample_rate > 96000))) continue;
            if (par->codec_id != AV_CODEC_ID_AAC && par->codec_id != AV_CODEC_ID_AC3 &&
                par->codec_id != AV_CODEC_ID_EAC3) continue;
            AVCodecContext *audio = open_codec(stream, par->codec_id);
            if (audio) {
                decode->audio_index = (int)i;
                phone_log("Plex audio track %u: %s, %d channels at %d Hz", i,
                          avcodec_get_name(par->codec_id), par->ch_layout.nb_channels, par->sample_rate);
                return audio;
            }
        }
    }
    phone_log("Plex stream contained no supported audio track");
    return NULL;
}

static const char *open_movie(struct decoding *decode) {
    const AVInputFormat *matroska = av_find_input_format("matroska");
    if (!matroska) return "Matroska decoder unavailable";
    decode->format = avformat_alloc_context();
    if (!decode->format) return "Unable to allocate the video decoder";
    uint8_t *buffer = av_malloc(32768);
    if (!buffer) return "Unable to allocate the stream buffer";
    decode->io = avio_alloc_context(buffer, 32768, 0, decode->stream, stream_read, NULL, NULL);
    if (!decode->io) {
        av_free(buffer);
        return "Unable to open the stream buffer";
    }
    decode->format->pb = decode->io;
    decode->format->flags |= AVFMT_FLAG_CUSTOM_IO;
    decode->format->max_streams = 16;
    decode->format->max_index_size = 128 * 1024;
    decode->format->probesize = 256 * 1024;
    decode->format->max_analyze_duration = 1000000;
    decode->format->interrupt_callback.callback = cancelled;
    if (avformat_open_input(&decode->format, NULL, matroska, NULL) < 0)
        return "Plex did not return a readable Matroska stream";

    // Matroska carries decoder parameters in the header. Avoid reading movie
    // packets just to detect an unsupported stream.
    for (unsigned i = 0; i < decode->format->nb_streams; ++i) {
        AVStream *stream = decode->format->streams[i];
        const AVCodecParameters *par = stream->codecpar;
        if (par->codec_type == AVMEDIA_TYPE_VIDEO && !decode->video &&
            !(stream->disposition & AV_DISPOSITION_ATTACHED_PIC) &&
            par->width > 0 && par->width <= MAX_VIDEO_WIDTH &&
            par->height > 0 && par->height <= MAX_VIDEO_HEIGHT) {
            decode->video = open_codec(stream, AV_CODEC_ID_H264);
            if (decode->video) decode->video_index = (int)i;
        }
    }
    if (!decode->video) return "Plex must supply small H.264 video";
    decode->audio = open_audio_track(decode);
    decode->packet = av_packet_alloc();
    decode->frame = av_frame_alloc();
    if (!decode->packet || !decode->frame) return "Unable to allocate decoder frames";
    return NULL;
}

static int64_t frame_pts(const AVFrame *frame, const AVStream *stream, int64_t fallback) {
    int64_t stamp = frame->best_effort_timestamp;
    if (stamp == AV_NOPTS_VALUE) stamp = frame->pts;
    if (stamp == AV_NOPTS_VALUE || stream->time_base.num <= 0 || stream->time_base.den <= 0)
        return fallback;
    int64_t pts = av_rescale_q(stamp, stream->time_base, TIME_BASE_US);
    return pts < -1000000 || pts > MAX_MEDIA_US ? fallback : pts;
}

// Select one picture per 30 Hz slot on the original media timeline.
// Matroska's millisecond timestamps can round a frame just below its slot.
static int sample_picture(struct decoding *decode, int64_t pts) {
    if (decode->sample_slot < 0) decode->sample_origin = pts;
    int64_t elapsed = pts - decode->sample_origin;
    if (elapsed < 0) return 0;
    int64_t slot = (elapsed + VIDEO_TIMESTAMP_TOLERANCE_US) * VIDEO_FPS / 1000000;
    if (slot <= decode->sample_slot) return 0;
    decode->sample_slot = slot;
    return 1;
}

static int queue_picture(struct decoding *decode, int64_t pts) {
    pthread_mutex_lock(&player.lock);
    while (decode->picture_count == VIDEO_QUEUE && !decode->video_failed && !cancelled(NULL))
        pthread_cond_wait(&player.changed, &player.lock);
    int stopped = decode->video_failed || cancelled(NULL);
    if (!stopped) {
        struct video_picture *item = &decode->pictures[(decode->picture_head + decode->picture_count) % VIDEO_QUEUE];
        item->pts = pts;
        memcpy(item->rgba, decode->rgba, sizeof item->rgba);
        ++decode->picture_count;
        pthread_cond_broadcast(&player.changed);
    }
    pthread_mutex_unlock(&player.lock);
    return stopped ? -1 : 0;
}

static void *present_video(void *context) {
    struct decoding *decode = context;
    int64_t first_pts = AV_NOPTS_VALUE;
    for (;;) {
        pthread_mutex_lock(&player.lock);
        while (!decode->picture_count && !decode->video_end && !cancelled(NULL))
            pthread_cond_wait(&player.changed, &player.lock);
        if (!decode->picture_count || cancelled(NULL)) {
            pthread_mutex_unlock(&player.lock);
            break;
        }
        const struct video_picture *item = &decode->pictures[decode->picture_head];
        int64_t pts = item->pts;
        pthread_mutex_unlock(&player.lock);

        // Encode during decode-ahead time so the phone client can send a finished
        // picture without spending its update tick on BC7 compression.
        encode_video_frame(item->rgba, decode->encoded_picture);
        int timing_failed = wait_for_pts_until(pts, NULL, &decode->abandon);
        pthread_mutex_lock(&player.lock);
        while (player.paused && !cancelled(NULL) && !decode->abandon && !timing_failed)
            pthread_cond_wait(&player.changed, &player.lock);
        if (timing_failed || cancelled(NULL) || decode->abandon) {
            decode->video_failed = timing_failed && !cancelled(NULL) && !decode->abandon;
            pthread_cond_broadcast(&player.changed);
            pthread_mutex_unlock(&player.lock);
            break;
        }
        int64_t now = clock_us();
        int64_t lateness = now - (player.wall_origin + pts - player.media_origin);
        // Keep playback on the original timeline after a decoder stall.
        if (first_pts == AV_NOPTS_VALUE ||
            (lateness <= VIDEO_INTERVAL_US && now - decode->last_published_us >= VIDEO_INTERVAL_US / 2)) {
            memcpy(player.bc7, decode->encoded_picture, sizeof player.bc7);
            player.have_frame = 1;
            if (!++player.generation) ++player.generation;
            player.status.state = VIDEO_PLAYING;
            // The first frame of a resumed transcode can have a rebased PTS.
            if (first_pts == AV_NOPTS_VALUE) first_pts = pts;
            int64_t position = player.start_seconds + (pts - first_pts) / 1000000;
            player.status.position_seconds = position > INT_MAX ? INT_MAX : (int)position;
            player.status.has_position = 1;
            snprintf(player.status.message, sizeof player.status.message, "%s",
                     decode->audio_problem ? decode->audio_problem : "");
            decode->last_published_us = now;
        }
        decode->picture_head = (decode->picture_head + 1) % VIDEO_QUEUE;
        --decode->picture_count;
        pthread_cond_broadcast(&player.changed);
        pthread_mutex_unlock(&player.lock);
    }
    return NULL;
}

static int picture(struct decoding *decode, const AVFrame *frame) {
    if (frame->width < 1 || frame->width > MAX_VIDEO_WIDTH ||
        frame->height < 1 || frame->height > MAX_VIDEO_HEIGHT ||
        (frame->format != AV_PIX_FMT_YUV420P && frame->format != AV_PIX_FMT_YUVJ420P)) return -1;
    AVStream *stream = decode->format->streams[decode->video_index];
    int64_t pts = frame_pts(frame, stream, decode->next_video_pts);
    double rate = av_q2d(stream->avg_frame_rate);
    decode->next_video_pts = pts + (rate >= 1.0 && rate <= 120.0 ? (int64_t)(1000000.0 / rate) : 41667);
    if (!sample_picture(decode, pts)) return 0;
    clock_start(pts);
    // Decode interleaved audio early so the mixer can keep its short lead.
    if (wait_for_pts(pts - VIDEO_DECODE_LEAD_US, NULL)) return -1;

    AVRational aspect = av_guess_sample_aspect_ratio(decode->format, stream, (AVFrame *)frame);
    double ratio = (double)frame->width / frame->height;
    double pixel_ratio = av_q2d(aspect);
    if (pixel_ratio >= 0.125 && pixel_ratio <= 8.0) ratio *= pixel_ratio;
    int width = VIDEO_WIDTH, height = VIDEO_HEIGHT;
    if (ratio > 1.0) height = (int)(VIDEO_WIDTH / ratio + 0.5);
    else width = (int)(VIDEO_HEIGHT * ratio + 0.5);
    if (width < 1) width = 1;
    if (height < 1) height = 1;
    decode->scale = sws_getCachedContext(decode->scale, frame->width, frame->height, frame->format,
                                        width, height, AV_PIX_FMT_RGBA, decode->scale_flags,
                                        NULL, NULL, NULL);
    if (!decode->scale) return -1;
    uint8_t *pixels[4] = {decode->scaled};
    int stride[4] = {(VIDEO_WIDTH + 16) * 4};
    if (sws_scale(decode->scale, (const uint8_t *const *)frame->data, frame->linesize,
                  0, frame->height, pixels, stride) != height) return -1;
    memset(decode->rgba, 0, sizeof decode->rgba);
    for (size_t i = 3; i < sizeof decode->rgba; i += 4) decode->rgba[i] = 255;
    size_t start = (size_t)(((VIDEO_HEIGHT - height) / 2) * VIDEO_WIDTH +
                           (VIDEO_WIDTH - width) / 2) * 4;
    for (int y = 0; y < height; ++y)
        memcpy(decode->rgba + start + (size_t)y * VIDEO_WIDTH * 4,
               decode->scaled + (size_t)y * (size_t)stride[0], (size_t)width * 4);

    return queue_picture(decode, pts);
}

static void audio_status_locked(struct decoding *decode, const char *problem, int available) {
    player.status.audio_available = available;
    if (decode->audio_problem == problem) return;
    decode->audio_problem = problem;
    if (player.status.state == VIDEO_PLAYING)
        snprintf(player.status.message, sizeof player.status.message, "%s", problem ? problem : "");
}

static void audio_unavailable(struct decoding *decode, const char *problem) {
    pthread_mutex_lock(&player.lock);
    decode->audio_failed = 1;
    audio_status_locked(decode, problem, 0);
    pthread_cond_broadcast(&player.changed);
    pthread_mutex_unlock(&player.lock);
}

// Called only from the UI's live-picture tick. All SDK audio calls stay on
// the thread that handles registration, visibility and page transitions.
void video_audio_tick(void) {
    pthread_mutex_lock(&player.lock);
    if (player.paused || player.audio_finished || player.finished || cancelled(NULL)) {
        tv_close(&player.tv);
    } else if (player.tv.count) {
        int n = tv_send(&player.tv, clock_us(), atomic_load_explicit(&movie_volume, memory_order_relaxed));
        if (n != 0) player.status.audio_available = n > 0;
    }
    pthread_mutex_unlock(&player.lock);
}

static int send_audio_block(struct decoding *decode, struct pcm_block *block) {
    pthread_mutex_lock(&player.lock);
    if (cancelled(NULL) || decode->audio_failed || decode->abandon) {
        pthread_mutex_unlock(&player.lock);
        return -1;
    }
    int64_t due = player.wall_origin + block->pts - player.media_origin - AUDIO_LEAD_US;
    if (player.paused || clock_us() < due) {
        pthread_mutex_unlock(&player.lock);
        return 0;
    }
    tv_queue(&player.tv, block->samples, due);
    pthread_mutex_unlock(&player.lock);
    return 1;
}

static void *output_audio(void *context) {
    struct decoding *decode = context;
    int64_t complete_at = AV_NOPTS_VALUE;
    int finishing = 0;
    for (;;) {
        pthread_mutex_lock(&player.lock);
        while (!decode->audio_count && !decode->audio_end && !decode->audio_failed &&
               !decode->abandon && !cancelled(NULL))
            pthread_cond_wait(&player.changed, &player.lock);
        if (!decode->audio_count || decode->audio_failed || decode->abandon || cancelled(NULL)) {
            finishing = decode->audio_end && !decode->audio_failed && !decode->abandon && !cancelled(NULL);
            pthread_mutex_unlock(&player.lock);
            break;
        }
        struct pcm_block block = decode->queue[decode->audio_head];
        decode->audio_head = (decode->audio_head + 1) % PCM_QUEUE;
        --decode->audio_count;
        pthread_cond_broadcast(&player.changed);
        pthread_mutex_unlock(&player.lock);

        // The foreground TV mixer consumes 48 kHz stereo before each video PTS.
        int sent = 0;
        while (!sent && !wait_for_pts_until(block.pts - AUDIO_LEAD_US, NULL, &decode->abandon))
            sent = send_audio_block(decode, &block);
        if (sent <= 0) break;
        complete_at = block.pts + (int64_t)PCM_FRAMES * 1000000 / PCM_RATE;
    }

    // The final samples were queued early, so keep control through their
    // presentation time. Pause or stop still releases immediately.
    if (finishing && complete_at != AV_NOPTS_VALUE)
        wait_for_pts_until(complete_at, NULL, &decode->abandon);
    pthread_mutex_lock(&player.lock);
    player.audio_finished = 1;
    decode->audio_failed = 1;
    player.status.audio_available = 0;
    pthread_cond_broadcast(&player.changed);
    pthread_mutex_unlock(&player.lock);
    return NULL;
}

static void start_audio(struct decoding *decode) {
    if (!decode->audio) {
        audio_unavailable(decode, "Playing without audio (no supported track)");
        return;
    }
    int error = pthread_create(&decode->audio_thread, NULL, output_audio, decode);
    if (error) {
        phone_log("Could not start the audio worker (%d)", error);
        audio_unavailable(decode, "Playing without audio (worker unavailable)");
        return;
    }
    decode->audio_started = 1;
}

static int queue_audio(struct decoding *decode, const int16_t *samples, int64_t pts) {
    pthread_mutex_lock(&player.lock);
    while (decode->audio_count == PCM_QUEUE && !decode->audio_failed && !cancelled(NULL))
        pthread_cond_wait(&player.changed, &player.lock);
    int stopped = decode->audio_failed || cancelled(NULL);
    if (!stopped) {
        struct pcm_block *block = &decode->queue[(decode->audio_head + decode->audio_count) % PCM_QUEUE];
        block->pts = pts;
        memcpy(block->samples, samples, sizeof block->samples);
        ++decode->audio_count;
        pthread_cond_broadcast(&player.changed);
    }
    pthread_mutex_unlock(&player.lock);
    return stopped ? -1 : 0;
}

static int audio_frame(struct decoding *decode, const AVFrame *frame) {
    if (!decode->audio_started) return 0;
    pthread_mutex_lock(&player.lock);
    int failed = decode->audio_failed;
    pthread_mutex_unlock(&player.lock);
    if (failed) return 0;
    if (frame->sample_rate < 8000 || frame->sample_rate > 96000 ||
        frame->nb_samples < 1 || frame->nb_samples > 4096 ||
        frame->ch_layout.nb_channels < 1 || frame->ch_layout.nb_channels > 8) return -1;
    AVChannelLayout input_layout = frame->ch_layout;
    if (input_layout.order == AV_CHANNEL_ORDER_UNSPEC)
        av_channel_layout_default(&input_layout, frame->ch_layout.nb_channels);
    if (!decode->resample || decode->audio_format != frame->format ||
        decode->audio_rate != frame->sample_rate ||
        av_channel_layout_compare(&decode->audio_layout, &input_layout)) {
        const AVChannelLayout stereo = AV_CHANNEL_LAYOUT_STEREO;
        swr_free(&decode->resample);
        av_channel_layout_uninit(&decode->audio_layout);
        if (av_channel_layout_copy(&decode->audio_layout, &input_layout) < 0 ||
            swr_alloc_set_opts2(&decode->resample, &stereo, AV_SAMPLE_FMT_S16, PCM_RATE,
                                &decode->audio_layout, frame->format, frame->sample_rate, 0, NULL) < 0 ||
            swr_init(decode->resample) < 0) return -1;
        decode->audio_format = frame->format;
        decode->audio_rate = frame->sample_rate;
    }
    AVStream *stream = decode->format->streams[decode->audio_index];
    int64_t pts = frame_pts(frame, stream, decode->next_audio_pts);
    decode->next_audio_pts = pts + (int64_t)frame->nb_samples * 1000000 / frame->sample_rate;
    int bound = swr_get_out_samples(decode->resample, frame->nb_samples);
    if (bound < 0 || bound > PCM_MAX_CONVERT) return -1;
    uint8_t *out[] = {(uint8_t *)decode->converted};
    int got = swr_convert(decode->resample, out, PCM_MAX_CONVERT,
                          (const uint8_t **)frame->extended_data, frame->nb_samples);
    if (got < 0) return -1;
    clock_start(pts);
    for (unsigned at = 0; at < (unsigned)got;) {
        if (!decode->pending_count) decode->pending_pts = pts + (int64_t)at * 1000000 / PCM_RATE;
        unsigned take = (unsigned)got - at;
        if (take > PCM_FRAMES - decode->pending_count) take = PCM_FRAMES - decode->pending_count;
        memcpy(decode->pending + decode->pending_count * 2, decode->converted + at * 2,
               (size_t)take * 2 * sizeof decode->pending[0]);
        decode->pending_count += take;
        at += take;
        if (decode->pending_count == PCM_FRAMES) {
            decode->pending_count = 0;
            if (queue_audio(decode, decode->pending, decode->pending_pts)) return 0;
        }
    }
    return 0;
}

static int decode_packet(struct decoding *decode, AVCodecContext *codec,
                         const AVPacket *packet, int video) {
    int result = avcodec_send_packet(codec, packet);
    if (result < 0 && result != AVERROR_EOF) return -1;
    while (!cancelled(NULL) && (result = avcodec_receive_frame(codec, decode->frame)) >= 0) {
        int bad = video ? picture(decode, decode->frame) : audio_frame(decode, decode->frame);
        av_frame_unref(decode->frame);
        if (bad) return -1;
    }
    return result == AVERROR(EAGAIN) || result == AVERROR_EOF || cancelled(NULL) ? 0 : -1;
}

static const char *play_movie(struct decoding *decode) {
    if (pthread_create(&decode->video_thread, NULL, present_video, decode))
        return "Could not start the video presenter";
    decode->video_started = 1;
    start_audio(decode);
    int read_result = 0;
    int audio_ok = decode->audio_started;
    while (!cancelled(NULL) && (read_result = av_read_frame(decode->format, decode->packet)) >= 0) {
        int result = 0;
        if (decode->packet->size < 0 || decode->packet->size > MAX_PACKET_BYTES) result = -1;
        else if (decode->packet->stream_index == decode->video_index)
            result = decode_packet(decode, decode->video, decode->packet, 1);
        else if (audio_ok && decode->packet->stream_index == decode->audio_index &&
                 decode_packet(decode, decode->audio, decode->packet, 0)) {
            audio_ok = 0;
            phone_log("Could not decode audio stream %d", decode->audio_index);
            audio_unavailable(decode, "Playing without audio (track could not be decoded)");
        }
        av_packet_unref(decode->packet);
        if (result) return "Could not decode the Plex video";
    }
    if (cancelled(NULL)) return NULL;
    if (read_result != AVERROR_EOF) return "Video stream was interrupted";
    if (decode_packet(decode, decode->video, NULL, 1) || decode->sample_slot < 0)
        return "Plex sent no playable video";
    if (audio_ok) {
        decode_packet(decode, decode->audio, NULL, 0);
        if (decode->pending_count) {
            memset(decode->pending + decode->pending_count * 2, 0,
                   (PCM_FRAMES - decode->pending_count) * 2 * sizeof decode->pending[0]);
            queue_audio(decode, decode->pending, decode->pending_pts);
        }
    }
    return NULL;
}

static int release_movie(struct decoding *decode, int drain) {
    if (!decode) return 0;
    pthread_mutex_lock(&player.lock);
    if (!drain) {
        decode->abandon = 1;
        decode->audio_count = decode->picture_count = 0;
    }
    decode->audio_end = decode->video_end = 1;
    pthread_cond_broadcast(&player.changed);
    pthread_mutex_unlock(&player.lock);
    if (decode->audio_started) pthread_join(decode->audio_thread, NULL);
    if (decode->video_started) pthread_join(decode->video_thread, NULL);
    int video_failed = decode->video_failed;
    av_packet_free(&decode->packet);
    av_frame_free(&decode->frame);
    avcodec_free_context(&decode->video);
    avcodec_free_context(&decode->audio);
    swr_free(&decode->resample);
    av_channel_layout_uninit(&decode->audio_layout);
    sws_freeContext(decode->scale);
    avformat_close_input(&decode->format);
    if (decode->io) {
        av_freep(&decode->io->buffer);
        avio_context_free(&decode->io);
    }
    if (decode->stream) net_close(decode->stream);
    free(decode);
    return video_failed;
}

static void *decode_movie(void *unused) {
    (void)unused;
    struct pv_video_request request = {0};
    struct decoding *decode = calloc(1, sizeof *decode);
    const char *error = NULL;
    int prepared = 0;
    if (!decode) error = "Unable to allocate a video player";
    else if (!cancelled(NULL)) {
        enum pv_quality quality = player.quality;
        decode->scale_flags = quality == PV_QUALITY_HIGH ? SWS_LANCZOS : SWS_BILINEAR;
        int result = pv_video_prepare_quality(&player.config, player.movie_id, player.start_seconds,
                                              quality, &request);
        if (result) error = pv_error_text(result);
        else {
            prepared = 1;
            if (!cancelled(NULL)) {
                int status = net_open(request.url, request.headers, &decode->stream);
                if (status == 401 || status == 403) error = pv_error_text(PV_AUTH);
                else if (status < 0) error = pv_error_text(PV_OFFLINE);
                else if (status) error = "Could not open the Plex video stream";
                else {
                    decode->sample_slot = -1;
                    error = open_movie(decode);
                    if (!error) error = play_movie(decode);
                }
            }
        }
    }
    if (release_movie(decode, !error && !cancelled(NULL)) && !error && !cancelled(NULL))
        error = "Invalid video presentation timestamps";
    if (prepared) pv_video_stop_session(&request);
    pthread_mutex_lock(&player.lock);
    memset(&player.config, 0, sizeof player.config);
    player.status.state = cancelled(NULL) ? VIDEO_IDLE : error ? VIDEO_FAILED : VIDEO_EOF;
    player.status.audio_available = 0;
    snprintf(player.status.message, sizeof player.status.message, "%s",
             cancelled(NULL) ? "" : error ? error : "Playback ended");
    player.finished = 1;
    pthread_cond_broadcast(&player.changed);
    pthread_mutex_unlock(&player.lock);
    return NULL;
}

int video_start(const struct pv_config *config, const char *movie_id) {
    return video_start_at(config, movie_id, 0);
}

int video_start_at(const struct pv_config *config, const char *movie_id, int seconds) {
    if (!config || !movie_id || !*movie_id || seconds < 0 ||
        strlen(movie_id) >= sizeof player.movie_id) return -1;
    pthread_mutex_lock(&player.lock);
    if (player.thread_valid && !player.finished) {
        pthread_mutex_unlock(&player.lock);
        return -1;
    }
    int join = player.thread_valid;
    pthread_t old = player.thread;
    pthread_mutex_unlock(&player.lock);
    if (join) pthread_join(old, NULL);
    pthread_mutex_lock(&player.lock);
    tv_close(&player.tv);
    player.audio_finished = 0;
    player.thread_valid = player.finished = player.paused = player.have_frame = 0;
    player.wall_origin = player.media_origin = player.paused_at = 0;
    player.status = (struct video_status){.state = VIDEO_OPENING};
    snprintf(player.status.message, sizeof player.status.message, "%s", "Opening Plex video");
    player.config = *config;
    snprintf(player.movie_id, sizeof player.movie_id, "%s", movie_id);
    player.start_seconds = seconds;
    player.quality = atomic_load_explicit(&preferred_quality, memory_order_relaxed);
    atomic_store_explicit(&stopping, 0, memory_order_relaxed);
    int result = pthread_create(&player.thread, NULL, decode_movie, NULL);
    if (!result) player.thread_valid = 1;
    else {
        player.status.state = VIDEO_FAILED;
        snprintf(player.status.message, sizeof player.status.message, "%s", "Couldn't start the video worker");
    }
    pthread_mutex_unlock(&player.lock);
    return result ? -1 : 0;
}

void video_pause(int paused) {
    pthread_mutex_lock(&player.lock);
    if (player.thread_valid && !player.finished && !cancelled(NULL) && player.paused != !!paused) {
        int64_t now = clock_us();
        player.paused = !!paused;
        if (paused) {
            player.paused_at = now;
            player.status.state = VIDEO_PAUSED;
            tv_close(&player.tv);
        } else {
            if (player.wall_origin) player.wall_origin += now - player.paused_at;
            player.status.state = player.have_frame ? VIDEO_PLAYING : VIDEO_OPENING;
        }
        pthread_cond_broadcast(&player.changed);
    }
    pthread_mutex_unlock(&player.lock);
}

void video_set_volume(unsigned volume) {
    if (volume > PV_VOLUME_MAX) volume = PV_VOLUME_MAX;
    atomic_store_explicit(&movie_volume, volume, memory_order_relaxed);
}

void video_set_quality(enum pv_quality quality) {
    if (quality == PV_QUALITY_STANDARD || quality == PV_QUALITY_HIGH)
        atomic_store_explicit(&preferred_quality, quality, memory_order_relaxed);
}

void video_stop(void) {
    pthread_mutex_lock(&player.lock);
    player.have_frame = 0;
    tv_close(&player.tv);
    if (player.thread_valid && !player.finished) {
        atomic_store_explicit(&stopping, 1, memory_order_relaxed);
        player.status.state = VIDEO_STOPPING;
        snprintf(player.status.message, sizeof player.status.message, "%s", "Closing Plex video");
        pthread_cond_broadcast(&player.changed);
    } else {
        player.status.state = VIDEO_IDLE;
        player.status.audio_available = 0;
        player.status.message[0] = 0;
    }
    pthread_mutex_unlock(&player.lock);
}

void video_shutdown(void) {
    video_stop();
    if (player.thread_valid) pthread_join(player.thread, NULL);
    pthread_mutex_lock(&player.lock);
    player.thread_valid = 0;
    pthread_mutex_unlock(&player.lock);
}

void video_status(struct video_status *out) {
    if (!out) return;
    pthread_mutex_lock(&player.lock);
    *out = player.status;
    pthread_mutex_unlock(&player.lock);
}

int video_frame(unsigned *generation, uint8_t bc7[VIDEO_BC7_BYTES]) {
    if (!generation || !bc7) return 0;
    pthread_mutex_lock(&player.lock);
    int changed = player.have_frame && player.generation != *generation;
    if (changed) {
        memcpy(bc7, player.bc7, sizeof player.bc7);
        *generation = player.generation;
    }
    pthread_mutex_unlock(&player.lock);
    return changed;
}
