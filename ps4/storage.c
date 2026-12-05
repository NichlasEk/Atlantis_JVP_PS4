#include "assets.h"
#include <dirent.h>
#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <sys/stat.h>
#include <string.h>
#include <unistd.h>
#include <orbis/libkernel.h>

extern int kernel_flock(int, int) __asm__("sceKernelFlock");
int flock(int fd, int operation) { return kernel_flock(fd,operation); }

#define ASSETS_AT(root) {root "/game",root "/images/",root "/media/Atlantis.cue",root "/media/Atlantis.bin"}
static const AtlantisAssets bundled=ASSETS_AT("/app0");
static const AtlantisAssets external=ASSETS_AT(ATLANTIS_EXTERNAL_ASSETS);
const AtlantisAssets *ps4_assets=&bundled;

static FILE *runtime_log;
int __wrap_fprintf(FILE *stream,const char *format,...) {
    va_list args;
    va_start(args,format);
    if (stream==stderr && runtime_log) {
        va_list copy;
        va_copy(copy,args);
        vfprintf(runtime_log,format,copy);
        va_end(copy);
    }
    int result=vfprintf(stream,format,args);
    va_end(args);
    return result;
}
static int seed_file(const char *name) {
    char src[512],dst[512],tmp[520];
    snprintf(src,sizeof(src),"%s/%s",ps4_assets->game,name);
    struct stat st;
    if (stat(src,&st)) return 0;
    if (S_ISDIR(st.st_mode)) {
        if (!strcmp(name,".") || !strcmp(name,"..")) return 1;
        snprintf(dst,sizeof(dst),GAME_ROOT "/%s",name);
        return !mkdir(dst,0700) || errno==EEXIST;
    }
    if (!S_ISREG(st.st_mode)) return 1;
    snprintf(dst,sizeof(dst),GAME_ROOT "/%s",name);
    if (!stat(dst,&st)) return 1;
    snprintf(tmp,sizeof(tmp),"%s.tmp",dst);
    FILE *from=fopen(src,"rb"), *to=fopen(tmp,"wb");
    int ok=from && to;
    if (ok) {
        char buf[16384];
        size_t n;
        while ((n=fread(buf,1,sizeof(buf),from))) if (fwrite(buf,1,n,to)!=n) { ok=0; break; }
        if (ferror(from)) ok=0;
    }
    if (to && fclose(to)) ok=0;
    if (from) fclose(from);
    if (ok && !rename(tmp,dst)) return 1;
    unlink(tmp);
    return 0;
}
int ps4_prepare_storage(void) {
    if (mkdir(GAME_ROOT,0777) && errno!=EEXIST) return 0;
    runtime_log=fopen(GAME_ROOT "/runtime.log","w");
    if (runtime_log) setvbuf(runtime_log,NULL,_IOLBF,0);
    setvbuf(stderr,NULL,_IONBF,0);
    fprintf(stderr,"Atlantis PS4 startup\n");
    DIR *dir=opendir(bundled.game);
    if (!dir && errno==ENOENT) {
        ps4_assets=&external;
        dir=opendir(ps4_assets->game);
    }
    fprintf(stderr,"[assets] game directory %s\n",ps4_assets->game);
    if (!dir) {
        fprintf(stderr,"[assets] cannot open game directory, errno %d\n",errno);
        return 0;
    }
    struct dirent *entry;
    int ok=1;
    while ((entry=readdir(dir)) && ok) ok=seed_file(entry->d_name);
    closedir(dir);
    return ok;
}
