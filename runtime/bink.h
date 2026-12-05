#ifndef ATLANTIS_BINK_H
#define ATLANTIS_BINK_H
#include "win32.h"

enum { BINK_MODULE = 0x07000000, BINK_CALL = 0xf3000000u };
uint32_t bink_export(const char *name);
int bink_dispatch(RecompCpu *cpu, uint32_t address);
void bink_mix(float *mix, unsigned frames);

#endif
