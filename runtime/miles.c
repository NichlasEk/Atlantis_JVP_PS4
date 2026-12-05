#include "win32.h"
#include "recomp_hal.h"
#include <SDL.h>
#include <limits.h>

int game_path(const char *, char [PATH_MAX]);
enum { NUM_SAMPLES = 256, SAMPLE_USER_OFFSET = 0x7c, SAMPLE_USER_SLOTS = 8 };
typedef struct {
    uint32_t handle, buffer, data, bytes, rate, channels, bits;
    int volume, pan, loops, decoded;
    float reverb_level, reverb_time, reflection_time;
} Sample;
static Sample samples[NUM_SAMPLES];
static uint32_t driver, error_msg;
static int master = 127;

static Sample *new_sample(RecompCpu *cpu) {
    for (unsigned i=0; i<NUM_SAMPLES; ++i) if (!samples[i].handle) {
        samples[i]=(Sample){ .handle=recomp_heap_alloc(cpu,256,1), .rate=22050,
            .channels=1, .bits=16, .volume=127, .pan=64, .loops=1 };
        return &samples[i];
    }
    return NULL;
}

static void volume(Sample *s) {
    hal_audio_set_volume_linear(s->buffer, (float)s->volume*master/(127*127));
    hal_audio_set_pan(s->buffer,(s->pan-64)*10000/64);
}

static int upload_wave(Sample *s, SDL_RWops *rw) {
    SDL_AudioSpec spec;
    uint8_t *pcm;
    uint32_t size;
    if (!rw || !SDL_LoadWAV_RW(rw,1,&spec,&pcm,&size)) return 0;
    SDL_AudioCVT cvt;
    if (SDL_BuildAudioCVT(&cvt,spec.format,spec.channels,spec.freq,AUDIO_S16LSB,spec.channels,spec.freq)<0) {
        SDL_FreeWAV(pcm);
        return 0;
    }
    uint8_t *src=pcm;
    if (cvt.needed) {
        cvt.len=size;
        cvt.buf=SDL_malloc((size_t)size*cvt.len_mult);
        if (!cvt.buf) { SDL_FreeWAV(pcm); return 0; }
        memcpy(cvt.buf,pcm,size);
        if (SDL_ConvertAudio(&cvt)<0) { SDL_free(cvt.buf); SDL_FreeWAV(pcm); return 0; }
        src=cvt.buf; size=cvt.len_cvt;
    }
    if (s->buffer) hal_audio_destroy_buffer(s->buffer);
    s->rate=spec.freq; s->channels=spec.channels; s->bits=16;
    s->buffer=hal_audio_create_buffer(s->rate,s->channels,16);
    hal_audio_upload_pcm(s->buffer,src,size);
    s->decoded=1;
    s->bytes=size;
    if (cvt.needed) SDL_free(cvt.buf);
    SDL_FreeWAV(pcm);
    return s->buffer!=0;
}

#define ARG(i) guest_arg(cpu,(i))
#define API(s) (!strcmp(name,(s)))
#define RET(v) return guest_return(cpu,argc,(v))

int miles_call(RecompCpu *cpu, const char *decorated) {
    const char *at=strrchr(decorated,'@');
    if (!at || strncmp(decorated,"_AIL_",5)) return 0;
    char name[64];
    size_t len=at-decorated-5;
    if (len>=sizeof(name)) return 0;
    memcpy(name,decorated+5,len);
    name[len]=0;
    unsigned argc=strtoul(at+1,NULL,10)/4;
    if (API("startup")) {
        if (!error_msg) error_msg=recomp_heap_alloc(cpu,256,1);
        RET(1);
    }
    if (API("last_error")) RET(error_msg);
    if (API("lock") || API("unlock") || API("shutdown")) RET(0);
    if (API("ms_count")) RET(SDL_GetTicks());
    if (API("waveOutOpen")) {
        if (!driver) driver=recomp_heap_alloc(cpu,1024,1);
        mem_w32(cpu,ARG(0),driver);
        if (ARG(1)) mem_w32(cpu,ARG(1),0);
        RET(driver ? 0 : 1);
    }
    if (API("waveOutClose")) RET(0);
    if (API("enumerate_3D_providers")) RET(0);
    if (API("get_DirectSound_info")) {
        if (ARG(1)) mem_w32(cpu,ARG(1),0);
        if (ARG(2)) mem_w32(cpu,ARG(2),0);
        RET(0);
    }
    if (API("mem_alloc_lock")) RET(recomp_heap_alloc(cpu,ARG(0),1));
    if (API("mem_free_lock")) { recomp_heap_free(cpu,ARG(0)); RET(0); }
    if (API("digital_master_volume")) RET(master);
    if (API("set_digital_master_volume")) {
        master=ARG(1); for (unsigned i=0;i<NUM_SAMPLES;++i) if(samples[i].buffer) volume(&samples[i]);
        RET(0);
    }
    if (API("digital_handle_release") || API("digital_handle_reacquire")) RET(1);
    if (API("allocate_sample_handle")) { Sample *s=new_sample(cpu); RET(s ? s->handle : 0); }
    if (API("open_stream")) {
        char path[PATH_MAX];
        const char *filename=(char *)cpu->mem+ARG(1);
        if (!game_path(filename,path)) RET(0);
        Sample *s=new_sample(cpu);
        if (!s) RET(0);
        if (!upload_wave(s,SDL_RWFromFile(path,"rb"))) {
            recomp_heap_free(cpu,s->handle); s->handle=0; RET(0);
        }
        fprintf(stderr,"[audio] stream %s, %u Hz %u channels\n",filename,s->rate,s->channels);
        RET(s->handle);
    }
    Sample *s=NULL;
    for (unsigned i=0; i<NUM_SAMPLES; ++i)
        if (samples[i].handle && samples[i].handle==ARG(0)) { s=&samples[i]; break; }
    if (!s) return 0;
    if (API("set_sample_reverb")) {
        s->reverb_level=mem_rf32(cpu,cpu->esp+8);
        s->reflection_time=mem_rf32(cpu,cpu->esp+12);
        s->reverb_time=mem_rf32(cpu,cpu->esp+16);
        RET(0);
    }
    if (API("set_sample_loop_block")) {
        /* Full-sample loops use the mixer loop flag, partial loops are recorded at sample start. */
        RET(0);
    }
    if (API("init_sample")) {
        hal_audio_destroy_buffer(s->buffer);
        uint32_t h=s->handle;
        *s=(Sample){ .handle=h,.rate=22050,.channels=1,.bits=16,.volume=127,.pan=64,.loops=1 };
        RET(0);
    }
    if (API("release_sample_handle") || API("close_stream")) {
        hal_audio_destroy_buffer(s->buffer); recomp_heap_free(cpu,s->handle); s->handle=0;
        RET(0);
    }
    if (API("set_sample_address")) {
        s->data=ARG(1); s->bytes=ARG(2); s->decoded=0; RET(0);
    }
    if (API("set_sample_type")) {
        s->channels=(ARG(1)&2) ? 2 : 1; s->bits=(ARG(1)&1) ? 16 : 8; RET(0);
    }
    if (API("set_sample_file")) {
        uint32_t p=ARG(1);
        if (p>cpu->mem_size-12 || mem_r32(cpu,p)!=0x46464952) RET(0);
        uint64_t bytes=(uint64_t)mem_r32(cpu,p+4)+8;
        if (bytes>cpu->mem_size-p || bytes>INT_MAX) RET(0);
        RET(upload_wave(s,SDL_RWFromConstMem(cpu->mem+p,bytes)));
    }
    if (API("set_sample_playback_rate") || API("set_stream_playback_rate")) {
        s->rate=ARG(1); hal_audio_set_frequency(s->buffer,s->rate); RET(0);
    }
    if (API("set_sample_volume") || API("set_stream_volume")) { s->volume=ARG(1); volume(s); RET(0); }
    if (API("set_sample_pan") || API("set_stream_pan")) { s->pan=ARG(1); volume(s); RET(0); }
    if (API("sample_pan") || API("stream_pan")) RET(s->pan);
    if (API("sample_volume") || API("stream_volume")) RET(s->volume);
    if (API("set_sample_loop_count") || API("set_stream_loop_count")) { s->loops=ARG(1); RET(0); }
    if (API("set_sample_user_data") || API("set_stream_user_data")) {
        /* Miles leaves application data intact across AIL_init_sample. */
        if (ARG(1)<SAMPLE_USER_SLOTS) mem_w32(cpu,s->handle+SAMPLE_USER_OFFSET+4*ARG(1),ARG(2));
        RET(0);
    }
    if (API("sample_user_data") || API("stream_user_data"))
        RET(ARG(1)<SAMPLE_USER_SLOTS ? mem_r32(cpu,s->handle+SAMPLE_USER_OFFSET+4*ARG(1)) : 0);
    if (API("set_sample_ms_position") || API("set_stream_ms_position")) {
        hal_audio_set_play_pos(s->buffer,(uint64_t)ARG(1)*s->rate*s->channels*(s->bits/8)/1000);
        RET(0);
    }
    if (API("start_sample") || API("start_stream") || API("resume_sample") ||
        (API("pause_stream") && !ARG(1))) {
        if (!s->decoded && s->data && s->data<=cpu->mem_size && s->bytes<=cpu->mem_size-s->data) {
            hal_audio_destroy_buffer(s->buffer);
            s->buffer=hal_audio_create_buffer(s->rate,s->channels,s->bits);
            hal_audio_upload_pcm(s->buffer,cpu->mem+s->data,s->bytes);
            s->decoded=1;
        }
        volume(s);
        if (API("start_sample") || API("start_stream")) hal_audio_set_play_pos(s->buffer,0);
        hal_audio_play(s->buffer,!s->loops);
        fprintf(stderr,"[audio] %s: %u bytes at %u Hz\n",name,s->bytes,s->rate);
        RET(0);
    }
    if (API("stop_sample") || API("pause_stream")) { hal_audio_stop(s->buffer); RET(0); }
    if (API("sample_status")) RET(hal_audio_is_playing(s->buffer) ? 4 : 2);
    return 0;
}
