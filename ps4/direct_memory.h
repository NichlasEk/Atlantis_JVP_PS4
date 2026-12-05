#ifndef ATLANTIS_DIRECT_MEMORY_H
#define ATLANTIS_DIRECT_MEMORY_H
#include <orbis/libkernel.h>

typedef struct {
    void *ptr;
    off_t physical;
    size_t bytes;
} DirectMemory;

static inline int direct_allocate(DirectMemory *m,size_t bytes) {
    m->bytes=(bytes+16383)&~(size_t)16383;
    if (sceKernelAllocateDirectMemory(0,sceKernelGetDirectMemorySize(),m->bytes,16384,
                                      ORBIS_KERNEL_WB_ONION,&m->physical)<0) return 0;
    m->ptr=NULL;
    if (sceKernelMapDirectMemory(&m->ptr,m->bytes,ORBIS_KERNEL_PROT_CPU_RW,0,m->physical,16384)<0) {
        sceKernelReleaseDirectMemory(m->physical,m->bytes);
        return 0;
    }
    return 1;
}
static inline void direct_release(DirectMemory *m) {
    sceKernelMunmap(m->ptr,m->bytes);
    sceKernelReleaseDirectMemory(m->physical,m->bytes);
}
#endif
