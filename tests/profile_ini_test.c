#include "win32.h"
#include <unistd.h>

static char directory[] = "/tmp/atlantis-ini-XXXXXX";

int resolve_game_path(const char *file, char path[PATH_MAX], int create) {
    (void)create;
    if (strcmp(file,"atl_save.ini")) return 0;
    snprintf(path,PATH_MAX,"%s/%s",directory,file);
    return 1;
}

static uint32_t invoke(RecompCpu *cpu, const char *api, const uint32_t *args, unsigned count) {
    uint32_t sp = cpu->esp;
    for (unsigned i = count; i; --i) push32(cpu,args[i-1]);
    push32(cpu,RECOMP_RETURN_SENTINEL);
    if (!profile_ini_call(cpu,api) || cpu->esp != sp) abort();
    return cpu->eax;
}

static int replay(RecompCpu *cpu) {
    enum { section=128, key=160, value=192, path=224, out=256 };
    strcpy((char *)cpu->mem+section,"Levels");
    strcpy((char *)cpu->mem+key,"Save0");
    strcpy((char *)cpu->mem+value,"grotto.sav");
    strcpy((char *)cpu->mem+path,"atl_save.ini");
    uint32_t read[] = {section,key,0,out,32,path};
    uint32_t write[] = {section,key,value,path};
    if (invoke(cpu,"GetPrivateProfileStringA",read,6) != 0 ||
        !invoke(cpu,"WritePrivateProfileStringA",write,4)) return 0;
    strcpy((char *)cpu->mem+section,"levels");
    strcpy((char *)cpu->mem+key,"save0");
    if (invoke(cpu,"GetPrivateProfileStringA",read,6) != 10 ||
        strcmp((char *)cpu->mem+out,"grotto.sav")) return 0;
    strcpy((char *)cpu->mem+value,"12");
    if (!invoke(cpu,"WritePrivateProfileStringA",write,4)) return 0;
    uint32_t number[] = {section,key,42,path};
    if (invoke(cpu,"GetPrivateProfileIntA",number,4) != 12) return 0;
    write[2] = 0;
    return invoke(cpu,"WritePrivateProfileStringA",write,4) &&
           invoke(cpu,"GetPrivateProfileIntA",number,4) == 42;
}

int main(void) {
    if (!mkdtemp(directory)) return 1;
    uint8_t memory[4096] = {0};
    RecompCpu cpu = {.mem = memory, .mem_size = sizeof(memory), .esp = sizeof(memory)};
    int ok = replay(&cpu);
    char path[PATH_MAX];
    resolve_game_path("atl_save.ini",path,0);
    unlink(path);
    rmdir(directory);
    return ok ? 0 : 1;
}
