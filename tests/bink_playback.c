#include "bink.h"
#include "recomp_hal.h"
#include <math.h>
#include <stdarg.h>

/* The ABI replay runs the mixer on the same thread as the decoder. */
void hal_audio_lock(void) {}
void hal_audio_unlock(void) {}
void recomp_unimplemented(RecompCpu *cpu, uint32_t pc, const char *why) {
    fprintf(stderr, "%08x: %s\n", pc, why);
    cpu->halted = 1;
}

static uint32_t call(RecompCpu *cpu, const char *name, ...) {
    unsigned argc = strtoul(strrchr(name,'@')+1, NULL, 10)/4;
    uint32_t args[7];
    va_list ap;
    va_start(ap, name);
    for (unsigned i=0; i<argc; ++i) args[i] = va_arg(ap, unsigned);
    va_end(ap);
    uint32_t sp = cpu->esp;
    for (unsigned i=argc; i; --i) push32(cpu, args[i-1]);
    push32(cpu, RECOMP_RETURN_SENTINEL);
    if (!bink_dispatch(cpu,bink_export(name)) || cpu->halted || cpu->esp != sp) exit(1);
    return cpu->eax;
}

int main(int argc, char **argv) {
    if (argc != 2 || strlen(argv[1]) >= 256) return 1;
    RecompCpu cpu = {0};
    cpu.mem_size = 144u << 20;
    cpu.mem = calloc(1,cpu.mem_size);
    if (!cpu.mem) return 1;
    cpu.esp = 0x10000;
    uint32_t path = 0x11000, pixels = 0x20000;
    snprintf((char *)cpu.mem+path, 512, "C:\\Atlantis\\Movies\\%s", argv[1]);
    uint32_t movie = call(&cpu,"_BinkOpen@8",path,0u);
    if (!movie) return 1;
    uint32_t width = mem_r32(&cpu,movie), height = mem_r32(&cpu,movie+4);
    uint32_t total = mem_r32(&cpu,movie+8);
    if (width != 640 || height != 480 || total < 15) return 1;
    unsigned changes = 0;
    uint32_t previous = 0;
    float peak = 0, audio[8192];
    for (uint32_t i=1; i<=total; ++i) {
        if (mem_r32(&cpu,movie+12) != i || call(&cpu,"_BinkDoFrame@4",movie)) return 1;
        if (i%10 == 0) {
            call(&cpu,"_BinkCopyToBuffer@28",movie,pixels,width*2,height,0u,0u,10u);
            uint32_t hash = 2166136261u;
            for (unsigned j=0; j<width*height; j+=101)
                hash = (hash ^ mem_r16(&cpu,pixels+j*2)) * 16777619u;
            changes += hash != previous;
            previous = hash;
        }
        memset(audio,0,sizeof(audio));
        bink_mix(audio,4096);
        for (unsigned j=0; j<8192; ++j) peak = fmaxf(peak,fabsf(audio[j]));
        call(&cpu,"_BinkNextFrame@4",movie);
    }
    call(&cpu,"_BinkGoto@12",movie,total/2,1u);
    if (mem_r32(&cpu,movie+12) != total/2 || call(&cpu,"_BinkDoFrame@4",movie)) return 1;
    if (!call(&cpu,"_BinkPause@8",movie,1u) || !call(&cpu,"_BinkWait@4",movie)) return 1;
    memset(audio,0,sizeof(audio));
    bink_mix(audio,4096);
    for (unsigned i=0; i<8192; ++i) if (audio[i] != 0) return 1;
    if (call(&cpu,"_BinkPause@8",movie,0u)) return 1;
    call(&cpu,"_BinkClose@4",movie);
    free(cpu.mem);
    printf("%s: %u frames decoded, %u changed RGB565 samples, audio peak %.3f\n",
           argv[1],total,changes,peak);
    return changes > 3 && peak > 0.001f ? 0 : 1;
}
