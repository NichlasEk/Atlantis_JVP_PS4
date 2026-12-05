#include "bink.h"
#include "recomp_hal.h"
#include <limits.h>
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/audio_fifo.h>
#include <libavutil/time.h>
#include <libswresample/swresample.h>
#include <libswscale/swscale.h>

int game_path(const char *win, char out[PATH_MAX]);

enum { MIX_RATE = 44100 };
typedef struct Movie {
    struct Movie *next;
    uint32_t handle, number, total, decoded;
    int paused, started;
    int64_t epoch, paused_at, skip_samples;
#ifdef __ORBIS__
    uint64_t mixer_frames;
#endif
    AVFormatContext *file;
    AVCodecContext *video, *audio;
    int vi, ai;
    AVRational frame_time;
    AVFrame *picture, *sound;
    AVPacket *packet;
    struct SwsContext *scale;
    struct SwrContext *resample;
    AVAudioFifo *fifo;
    uint8_t *pcm;
    unsigned pcm_capacity;
} Movie;

/* All list mutations and FIFO access share the SDL mixer lock. */
static Movie *movies;
static void dispose(Movie *m) {
    if (!m) return;
    if (m->fifo) av_audio_fifo_free(m->fifo);
    av_freep(&m->pcm);
    swr_free(&m->resample);
    sws_freeContext(m->scale);
    av_frame_free(&m->picture);
    av_frame_free(&m->sound);
    av_packet_free(&m->packet);
    avcodec_free_context(&m->audio);
    avcodec_free_context(&m->video);
    avformat_close_input(&m->file);
    free(m);
}

void bink_mix(float *mix, unsigned frames) {
    float samples[1024 * 2];
    for (Movie *m = movies; m; m = m->next) {
        if (!m->fifo || !m->started || m->paused) continue;
#ifdef __ORBIS__
        m->mixer_frames += frames;
#endif
        unsigned offset = 0;
        while (offset < frames) {
            unsigned count = FFMIN(FFMIN(frames-offset, 1024u), (unsigned)av_audio_fifo_size(m->fifo));
            void *out = samples;
            if (!count || av_audio_fifo_read(m->fifo, &out, count) != (int)count) break;
            for (unsigned i = 0; i < count*2; ++i) mix[offset*2+i] += samples[i];
            offset += count;
        }
    }
}

static AVCodecContext *decoder(AVFormatContext *file, int stream) {
    AVCodecParameters *p = file->streams[stream]->codecpar;
    const AVCodec *codec = avcodec_find_decoder(p->codec_id);
    AVCodecContext *ctx = codec ? avcodec_alloc_context3(codec) : NULL;
    if (ctx && (avcodec_parameters_to_context(ctx, p) < 0 || avcodec_open2(ctx, codec, NULL) < 0))
        avcodec_free_context(&ctx);
    return ctx;
}

static uint32_t open_movie(RecompCpu *cpu, const char *name, int mute) {
    char path[PATH_MAX];
    if (!game_path(name, path)) {
        fprintf(stderr, "[Bink] File unavailable: %s\n", name);
        return 0;
    }
    Movie *m = calloc(1, sizeof(*m));
    if (!m) return 0;
    const AVInputFormat *bink = av_find_input_format("bink");
    if (!bink || avformat_open_input(&m->file, path, bink, NULL) < 0) goto fail;
    m->vi = av_find_best_stream(m->file, AVMEDIA_TYPE_VIDEO, -1, -1, NULL, 0);
    if (m->vi < 0 || !(m->video = decoder(m->file, m->vi))) goto fail;
    AVStream *video = m->file->streams[m->vi];
    m->frame_time = av_inv_q(video->avg_frame_rate.num ? video->avg_frame_rate : video->r_frame_rate);
    if (m->frame_time.num <= 0 || m->frame_time.den <= 0) m->frame_time = video->time_base;
    int64_t frames = av_rescale_q(video->duration, video->time_base, m->frame_time);
    if (frames < 1 || frames > INT_MAX) goto fail;
    m->total = frames;
    m->ai = mute ? -1 : av_find_best_stream(m->file, AVMEDIA_TYPE_AUDIO, -1, -1, NULL, 0);
    if (m->ai >= 0) {
        m->audio = decoder(m->file, m->ai);
        if (!m->audio) goto fail;
#if LIBAVUTIL_VERSION_INT >= AV_VERSION_INT(57, 28, 100)
        AVChannelLayout stereo = AV_CHANNEL_LAYOUT_STEREO;
        if (swr_alloc_set_opts2(&m->resample, &stereo, AV_SAMPLE_FMT_FLT, MIX_RATE,
            &m->audio->ch_layout, m->audio->sample_fmt, m->audio->sample_rate, 0, NULL) < 0) goto fail;
#else
        int64_t layout = m->audio->channel_layout;
        if (!layout) layout = av_get_default_channel_layout(m->audio->channels);
        m->resample = swr_alloc_set_opts(NULL, AV_CH_LAYOUT_STEREO, AV_SAMPLE_FMT_FLT, MIX_RATE,
            layout, m->audio->sample_fmt, m->audio->sample_rate, 0, NULL);
#endif
        if (!m->resample || swr_init(m->resample) < 0) goto fail;
        m->fifo = av_audio_fifo_alloc(AV_SAMPLE_FMT_FLT, 2, MIX_RATE);
        if (!m->fifo) goto fail;
    }
    m->picture = av_frame_alloc();
    m->sound = av_frame_alloc();
    m->packet = av_packet_alloc();
    if (!m->picture || !m->sound || !m->packet) goto fail;
    m->handle = recomp_heap_alloc(cpu, 64, 1);
    if (!m->handle) goto fail;
    m->number = 1;
    mem_w32(cpu, m->handle, m->video->width);
    mem_w32(cpu, m->handle+4, m->video->height);
    mem_w32(cpu, m->handle+8, m->total);
    mem_w32(cpu, m->handle+12, m->number);
    mem_w32(cpu, m->handle+20, m->frame_time.den);
    mem_w32(cpu, m->handle+24, m->frame_time.num);
    hal_audio_lock();
    m->next = movies;
    movies = m;
    hal_audio_unlock();
    fprintf(stderr, "[Bink] Opened %s (%dx%d, %u frames, %d Hz audio)\n", name,
        m->video->width, m->video->height, m->total, m->audio ? m->audio->sample_rate : 0);
    return m->handle;
fail:
    fprintf(stderr, "[Bink] Cannot initialize %s\n", name);
    dispose(m);
    return 0;
}

static int queue_sound(Movie *m) {
    if (avcodec_send_packet(m->audio, m->packet) < 0) return 0;
    int rc;
    while ((rc = avcodec_receive_frame(m->audio, m->sound)) >= 0) {
        int n = swr_get_out_samples(m->resample, m->sound->nb_samples);
        if (n <= 0 || n > MIX_RATE*2) return 0;
        av_fast_malloc(&m->pcm, &m->pcm_capacity, (size_t)n * 2 * sizeof(float));
        if (!m->pcm) return 0;
        n = swr_convert(m->resample, &m->pcm, n, (const uint8_t **)m->sound->extended_data, m->sound->nb_samples);
        if (n < 0) return 0;
        int skip = FFMIN(m->skip_samples, n);
        m->skip_samples -= skip;
        n -= skip;
        void *src = m->pcm + skip * 2 * sizeof(float);
        hal_audio_lock();
        int written = n ? av_audio_fifo_write(m->fifo, &src, n) : 0;
        hal_audio_unlock();
        if (written != n) return 0;
    }
    return rc == AVERROR(EAGAIN) || rc == AVERROR_EOF;
}

/* On the original disc each video packet is one frame, with its audio
 * packet(s) preceding it. Keep the decoded picture until BinkNextFrame. */
static int decode_to(Movie *m) {
    while (m->decoded < m->number) {
        if (av_read_frame(m->file, m->packet) < 0) return 0;
        int ok = 1;
        if (m->packet->stream_index == m->vi) {
            ok = avcodec_send_packet(m->video, m->packet) >= 0 &&
                 avcodec_receive_frame(m->video, m->picture) >= 0;
            if (ok) ++m->decoded;
        } else if (m->packet->stream_index == m->ai) {
            ok = queue_sound(m);
        }
        av_packet_unref(m->packet);
        if (!ok) return 0;
    }
    return 1;
}

static int64_t frame_us(const Movie *m) {
    return av_rescale_q(m->number-1, m->frame_time, AV_TIME_BASE_Q);
}

static int64_t playback_us(Movie *m) {
#ifdef __ORBIS__
    if (m->fifo) {
        hal_audio_lock();
        uint64_t frames = m->mixer_frames;
        hal_audio_unlock();
        return av_rescale(frames, AV_TIME_BASE, MIX_RATE);
    }
#endif
    return av_gettime_relative() - m->epoch;
}

static void start_clock(Movie *m) {
    if (m->started) return;
    hal_audio_lock();
    m->epoch = av_gettime_relative() - frame_us(m);
#ifdef __ORBIS__
    m->mixer_frames = av_rescale_q(m->number-1, m->frame_time, (AVRational){1,MIX_RATE});
#endif
    m->started = 1;
    hal_audio_unlock();
}

static int seek_movie(Movie *m, uint32_t target) {
    if (!target || target > m->total ||
        av_seek_frame(m->file, m->vi, 0, AVSEEK_FLAG_BACKWARD) < 0) return 0;
    avcodec_flush_buffers(m->video);
    if (m->audio) {
        avcodec_flush_buffers(m->audio);
        swr_close(m->resample);
        if (swr_init(m->resample) < 0) return 0;
    }
    hal_audio_lock();
    m->started = 0;
    if (m->fifo) av_audio_fifo_reset(m->fifo);
    hal_audio_unlock();
    m->decoded = 0;
    m->number = target;
    m->skip_samples = av_rescale_q(target-1, m->frame_time, (AVRational){1,MIX_RATE});
    return 1;
}

static int copy_picture(RecompCpu *cpu, Movie *m) {
    uint32_t dest = guest_arg(cpu,1), pitch = guest_arg(cpu,2), height = guest_arg(cpu,3);
    uint32_t x = guest_arg(cpu,4), y = guest_arg(cpu,5), type = guest_arg(cpu,6) & 15;
    enum AVPixelFormat format;
    unsigned bytes;
    switch (type) {
    case 3: format = AV_PIX_FMT_BGRA; bytes = 4; break;
    case 9: format = AV_PIX_FMT_RGB555LE; bytes = 2; break;
    case 10: format = AV_PIX_FMT_RGB565LE; bytes = 2; break;
    default: return 0;
    }
    AVFrame *p = m->picture;
    if (!p->data[0] || !dest || !pitch || y > height || p->height > height-y ||
        ((uint64_t)x+p->width)*bytes > pitch ||
        dest + ((uint64_t)y + p->height-1)*pitch + ((uint64_t)x+p->width)*bytes > cpu->mem_size) return 0;
    m->scale = sws_getCachedContext(m->scale, p->width,p->height,p->format,p->width,p->height,
                                    format,SWS_BILINEAR,NULL,NULL,NULL);
    if (!m->scale) return 0;
    uint8_t *dst[4] = {cpu->mem + dest + (size_t)y*pitch + x*bytes};
    int strides[4] = {(int)pitch};
    return sws_scale(m->scale,(const uint8_t * const *)p->data,p->linesize,0,p->height,dst,strides) == p->height;
}

enum { OPEN, CLOSE, WAIT, DO_FRAME, COPY, NEXT, PAUSE, GOTO_FRAME, SURFACE_TYPE,
       SET_SOUND, OPEN_MILES, OPEN_DS, SET_TRACK, SOFT_CURSOR, CHECK_CURSOR, RESTORE_CURSOR };
static const struct { const char *name; unsigned argc; } api[] = {
    {"_BinkOpen@8",2}, {"_BinkClose@4",1}, {"_BinkWait@4",1}, {"_BinkDoFrame@4",1},
    {"_BinkCopyToBuffer@28",7}, {"_BinkNextFrame@4",1}, {"_BinkPause@8",2}, {"_BinkGoto@12",3},
    {"_BinkDDSurfaceType@4",1}, {"_BinkSetSoundSystem@8",2}, {"_BinkOpenMiles@4",1},
    {"_BinkOpenDirectSound@4",1}, {"_BinkSetSoundTrack@4",1}, {"_BinkIsSoftwareCursor@8",2},
    {"_BinkCheckCursor@20",5}, {"_BinkRestoreCursor@4",1}
};

uint32_t bink_export(const char *name) {
    for (unsigned i=0; i<sizeof(api)/sizeof(api[0]); ++i)
        if (!strcmp(api[i].name,name)) return BINK_CALL+i*4;
    return 0;
}

int bink_dispatch(RecompCpu *cpu, uint32_t address) {
    uint32_t op = (address-BINK_CALL)/4;
    if ((address & 3) || op >= sizeof(api)/sizeof(api[0])) return 0;
    uint32_t arg = guest_arg(cpu,0), result = 0;
    static uint32_t sound_track;
    Movie **link = &movies;
    while (*link && (*link)->handle != arg) link = &(*link)->next;
    Movie *m = *link;
    switch (op) {
    case SET_TRACK: sound_track = arg; break;
    case SET_SOUND: case OPEN_MILES: case OPEN_DS: result = 1; break;
    case OPEN:
        if (arg && arg < cpu->mem_size && memchr(cpu->mem+arg,0,cpu->mem_size-arg))
            result = open_movie(cpu,(const char*)cpu->mem+arg,(guest_arg(cpu,1)&0x4000) && sound_track==UINT32_MAX);
        break;
    case CLOSE:
        if (m) {
            hal_audio_lock();
            *link = m->next;
            hal_audio_unlock();
            fprintf(stderr, "[Bink] Closed at frame %u/%u\n", m->decoded, m->total);
            recomp_heap_free(cpu,m->handle);
            dispose(m);
        }
        break;
    case SURFACE_TYPE:
        if (arg && arg <= cpu->mem_size-68) {
            uint32_t bits = mem_r32(cpu,arg+48);
            result = bits == 32 ? 3 : bits == 16 && mem_r32(cpu,arg+52)==0xf800 ? 10 : bits == 16 ? 9 : UINT32_MAX;
        } else result = UINT32_MAX;
        break;
    case WAIT: result = m && (m->paused || (m->started && playback_us(m) < frame_us(m))); break;
    case DO_FRAME:
        result = 1;
#ifdef __ORBIS__
        /* Catch up through the intervening packets. Only skip presenting
         * late pictures, so all reference frames and audio are decoded. */
        if (m && m->started && !m->paused && m->decoded < m->number) {
            int64_t due = 1 + av_rescale_q_rnd(playback_us(m), AV_TIME_BASE_Q,
                                               m->frame_time, AV_ROUND_DOWN);
            if (due > m->number) {
                m->number = (uint32_t)FFMIN(due, (int64_t)m->total);
                mem_w32(cpu,m->handle+12,m->number);
            }
        }
#endif
        if (m && decode_to(m)) { start_clock(m); result = 0; }
        else if (m) { fprintf(stderr,"[Bink] Decode failed at frame %u\n",m->number); mem_w32(cpu,m->handle+12,m->total-1); }
        break;
    case COPY:
        if (m && !copy_picture(cpu,m)) recomp_unimplemented(cpu,address,"invalid Bink copy destination");
        break;
    case NEXT:
        if (m && m->number < m->total) {
            mem_w32(cpu,m->handle+16,m->number);
            mem_w32(cpu,m->handle+12,++m->number);
        }
        break;
    case PAUSE:
        if (m) {
            int pause = !!guest_arg(cpu,1);
            hal_audio_lock();
            if (pause && !m->paused) m->paused_at = av_gettime_relative();
            if (!pause && m->paused && m->started) m->epoch += av_gettime_relative()-m->paused_at;
            m->paused = pause;
            hal_audio_unlock();
            result = pause;
        }
        break;
    case GOTO_FRAME:
        if (m && seek_movie(m,guest_arg(cpu,1))) mem_w32(cpu,m->handle+12,m->number);
        break;
    /* SDL owns the native cursor; no software cursor needs saving or restoring. */
    case SOFT_CURSOR: case CHECK_CURSOR: case RESTORE_CURSOR: break;
    }
    return guest_return(cpu,api[op].argc,result);
}
