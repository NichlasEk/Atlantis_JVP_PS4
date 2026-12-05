#include "win32.h"
#include "recomp_hal.h"
#include <fcntl.h>
#include <stdatomic.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

#ifdef __ORBIS__
#include "direct_memory.h"
#include "assets.h"
#define DISC_CUE (ps4_assets->cue)
#define DISC_BIN (ps4_assets->bin)
static DirectMemory cdda_memory;
#else
#define DISC_CUE MEDIA_DIR "/Atlantis.cue"
#define DISC_BIN MEDIA_DIR "/Atlantis.bin"
#endif
static uint64_t first_sample;
static int16_t *disc;
static uint32_t start[101], tracks, format = 10;
static _Atomic uint64_t cursor, limit;
static _Atomic int playing;

static int open_disc(void) {
    if (disc) return 1;
    FILE *cue = fopen(DISC_CUE,"r");
    if (!cue) return 0;
    char line[512];
    int track=0, m, s, f;
    while (fgets(line,sizeof(line),cue)) {
        if (sscanf(line," TRACK %d",&track)==1) continue;
        if (track>=1 && track<=99 && sscanf(line," INDEX 01 %d:%d:%d",&m,&s,&f)==3) {
            start[track]=(m*60+s)*75+f;
            tracks=track;
        }
    }
    fclose(cue);
    if (tracks!=14) {
        fprintf(stderr,"[cdda] expected 14 tracks, found %u in %s\n",tracks,DISC_CUE);
        return 0;
    }
#ifdef __ORBIS__
    /* Use the stream length, as in the DirectDraw file adapter. */
    FILE *raw=fopen(DISC_BIN,"rb");
    if (!raw) return 0;
    off_t size=fseeko(raw,0,SEEK_END)==0 ? ftello(raw) : -1;
    off_t offset=(off_t)start[2]*2352;
    if (size<=offset || fseeko(raw,offset,SEEK_SET)) { fclose(raw); return 0; }
    size_t bytes=(size_t)(size-offset);
    if (!direct_allocate(&cdda_memory,bytes)) { fclose(raw); return 0; }
    size_t n=fread(cdda_memory.ptr,1,bytes,raw);
    fclose(raw);
    if (n!=bytes) { direct_release(&cdda_memory); return 0; }
    fprintf(stderr,"[cdda] loaded %zu bytes of CD audio from %s\n",bytes,DISC_BIN);
    void *p=cdda_memory.ptr;
    first_sample=(uint64_t)start[2]*588;
#else
    struct stat st;
    if (stat(DISC_BIN,&st)) return 0;
    off_t size=st.st_size;
    int fd=open(DISC_BIN,O_RDONLY);
    if (fd<0) return 0;
    void *p=mmap(NULL,size,PROT_READ,MAP_PRIVATE,fd,0);
    close(fd);
    if (p==MAP_FAILED) return 0;
#endif
    start[tracks+1]=size/2352;
    disc=p;
    return 1;
}

/* Stereo 16-bit CDDA and the mixer both use 44.1 kHz. */
void mix_disc_audio(float *mix, unsigned frames) {
    if (!atomic_load(&playing)) return;
    uint64_t pos=atomic_load(&cursor), end=atomic_load(&limit);
    unsigned n=frames;
    if (n>end-pos) n=end-pos;
    for (unsigned i=0;i<2*n;++i) mix[i]+=disc[2*(pos-first_sample)+i]/32768.0f;
    atomic_store(&cursor,pos+n);
    if (pos+n==end) atomic_store(&playing,0);
}

static uint32_t sector_of(uint32_t t) {
    if (format==0) return (uint64_t)t*75/1000;
    uint32_t base=0;
    if (format==10) {
        uint32_t track=t&255;
        if (track<1 || track>tracks) return start[tracks+1];
        base=start[track];
        t>>=8;
    }
    return base+((t&255)*60+((t>>8)&255))*75+(t>>16);
}

static uint32_t time_at(uint32_t sector, int length) {
    if (!format) return (uint64_t)sector*1000/75;
    uint32_t track=1;
    if (format==10 && !length) {
        while (track<tracks && start[track+1]<=sector) ++track;
        sector-=start[track];
    }
    uint32_t msf=(sector/4500) | ((sector/75%60)<<8) | ((sector%75)<<16);
    return format==10 && !length ? track | (msf<<8) : msf;
}

int cd_command(RecompCpu *cpu) {
    uint32_t msg=guest_arg(cpu,1), flags=guest_arg(cpu,2), p=guest_arg(cpu,3);
    uint32_t rc=0;
    switch (msg) {
    case 0x803:
        if (!open_disc()) { rc=276; break; }
        mem_w32(cpu,p+4,0x101);
        break;
    case 0x804: case 0x808: case 0x809:
        atomic_store(&playing,0); break;
    case 0x80d:
        if (flags & 0x400) {
            format=mem_r32(cpu,p+4);
            if (format!=10 && format!=2 && format!=0) rc=282;
        }
        break;
    case 0x806: {
        if (!disc) { rc=257; break; }
        uint32_t a=flags&4 ? sector_of(mem_r32(cpu,p+4)) : atomic_load(&cursor)/588;
        uint32_t b=flags&8 ? sector_of(mem_r32(cpu,p+8)) : start[tracks+1];
        if (a<start[2] || b<=a || b>start[tracks+1]) { rc=282; break; }
        hal_audio_lock();
        atomic_store(&cursor,(uint64_t)a*588); atomic_store(&limit,(uint64_t)b*588);
        atomic_store(&playing,1);
        hal_audio_unlock();
        fprintf(stderr,"[CDDA] playing sectors %u..%u\n",a,b);
        break;
    }
    case 0x814: {
        uint32_t item=mem_r32(cpu,p+8), track=flags&16 ? mem_r32(cpu,p+12) : 0;
        uint32_t sector=atomic_load(&cursor)/588, value=0;
        if (track>tracks) { rc=282; break; }
        switch (item) {
        case 1: value=time_at(track ? start[track+1]-start[track] : start[tracks+1],1); break;
        case 2: value=time_at(track ? start[track] : sector,0); break;
        case 3: value=tracks; break;
        case 4: value=atomic_load(&playing) ? 526 : 525; break;
        case 5: case 7: value=disc!=NULL; break;
        case 6: value=format; break;
        case 8: value=1; while (value<tracks && start[value+1]<=sector) ++value; break;
        case 0x4001: value=track==1 ? 1089 : 1088; break;
        default: rc=274; break;
        }
        mem_w32(cpu,p+4,value);
        break;
    }
    default: rc=274; break;
    }
    return guest_return(cpu,4,rc);
}
