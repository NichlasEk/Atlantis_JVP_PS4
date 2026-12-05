#ifndef ATLANTIS_WIN32_H
#define ATLANTIS_WIN32_H
#include "recomp_cpu.h"

#include <limits.h>
int resolve_game_path(const char *win, char out[PATH_MAX], int create);
int profile_ini_call(RecompCpu *cpu, const char *name);

uint32_t guest_module(RecompCpu *cpu, const char *path, int load);
int guest_free_module(RecompCpu *cpu, uint32_t module);
uint32_t guest_export(uint32_t module, const char *name);
void guest_schedule(void);
uint32_t *guest_tls(void);
uint32_t *guest_error(void);
uint32_t guest_tick_count(void);
int thread_call(RecompCpu *cpu, const char *name);
int create_input(RecompCpu *cpu);
int input_dispatch(RecompCpu *cpu, uint32_t address);
int win32_call(RecompCpu *cpu, const char *symbol);
static inline uint32_t guest_arg(RecompCpu *cpu, unsigned index) {
    return mem_r32(cpu, cpu->esp + 4 * (1 + index));
}
static inline int guest_return(RecompCpu *cpu, unsigned argc, uint32_t value) {
    cpu->esp += 4 * (1 + argc);
    cpu->eax = value;
    return 1;
}
#endif
