#include "win32.h"
#include "bink.h"
#ifdef __ORBIS__
#include "direct_memory.h"
#include "assets.h"
#endif

typedef struct {
    const char *image, *name;
    uint32_t base, size, entry;
} Module;

typedef struct {
    const char *name;
    uint32_t version, functions, base, size;
} Shell;

typedef struct {
    uint32_t module;
    const char *name;
    uint32_t address;
} Export;

#include <strings.h>
#include "profile.h"

#define COUNT(array) (sizeof(array) / sizeof((array)[0]))
enum { MEMORY_SIZE = 384 * 1024 * 1024, STACK_TOP = 0x00300000, OUTPUT = 0x00200000 };

static unsigned references[COUNT(modules)] = {1};
static unsigned bink_references;

static unsigned char needs_reload[COUNT(modules)];

static int load_image(RecompCpu *cpu, const Module *m) {
    char path[4096];
#ifdef __ORBIS__
    const char *images = ps4_assets->images;
#else
    const char *images = IMAGE_DIR;
#endif
    if (snprintf(path, sizeof(path), "%s%s", images, m->image) >= (int)sizeof(path)) return 0;
    FILE *file = fopen(path, "rb");
    if (!file) {
        perror(path);
        return 0;
    }
    int valid = m->base <= cpu->mem_size && m->size <= cpu->mem_size - m->base
        && fread(cpu->mem + m->base, 1, m->size, file) == m->size
        && fgetc(file) == EOF && !ferror(file);
    fclose(file);
    if (!valid) fprintf(stderr, "Invalid module image %s\n", path);
    return valid;
}

static void notify_module(RecompCpu *cpu, const Module *m, uint32_t reason) {
    push32(cpu, 0);
    push32(cpu, reason);
    push32(cpu, m->base);
    push32(cpu, RECOMP_RETURN_SENTINEL);
    recomp_call(cpu, m->entry);
}

uint32_t guest_module(RecompCpu *cpu, const char *path, int load) {
    const char *component = path;
    for (const char *c = path; *c; ++c)
        if (*c == '/' || *c == '\\') component = c + 1;
    if (!strcasecmp(component, "binkw32.dll")) {
        if (load) ++bink_references;
        return bink_references ? BINK_MODULE : 0;
    }
    for (unsigned i = 0; i < COUNT(modules); ++i) {
        const Module *m = &modules[i];
        if (strcasecmp(m->name, component)) continue;
        if (load && !references[i]++) {
            if (needs_reload[i] && !load_image(cpu, m)) { references[i] = 0; return 0; }
            needs_reload[i] = 1;
            if (m->entry) {
                notify_module(cpu, m, 1);
                if (cpu->halted || !cpu->eax) { references[i] = 0; return 0; }
            }
        }
        return references[i] ? m->base : 0;
    }
    return 0;
}

int guest_free_module(RecompCpu *cpu, uint32_t module) {
    if (module == BINK_MODULE && bink_references) {
        --bink_references;
        return 1;
    }
    for (size_t i = 0; i < COUNT(modules); ++i) {
        const Module *m = &modules[i];
        if (m->base != module || !references[i]) continue;
        /* The main executable stays mapped for the lifetime of the process. */
        if (i == 0 && references[i] == 1) return 1;
        if (--references[i] == 0 && m->entry) notify_module(cpu, m, 0);
        return 1;
    }
    return 0;
}

uint32_t guest_export(uint32_t module, const char *name) {
    if (module == BINK_MODULE) return bink_references ? bink_export(name) : 0;
    for (size_t i = 0; i < COUNT(modules); ++i) {
        if (modules[i].base != module || !references[i]) continue;
        for (size_t j = 0; j < COUNT(exports); ++j)
            if (exports[j].module == module && !strcmp(exports[j].name, name)) return exports[j].address;
        break;
    }
    return 0;
}

static int trace_api, trace_stack;

static int compare_address(const void *key, const void *item) {
    uint32_t address = *(const uint32_t *)key;
    uint32_t candidate = ((const RecompDispatchEntry *)item)->addr;
    return (address > candidate) - (address < candidate);
}

static const RecompDispatchEntry *lookup(uint32_t address) {
    return bsearch(&address, g_recomp_dispatch_table, g_recomp_dispatch_count,
                   sizeof(RecompDispatchEntry), compare_address);
}

void recomp_unimplemented(RecompCpu *cpu, uint32_t pc, const char *detail) {
    fprintf(stderr, "Stopped at guest address 0x%08x (%s)\n", pc, detail);
    cpu->halted = 1;
}

/* Identical 821-byte MSVC copy implementations after normalizing the internal table addresses. */
static int is_crt_memmove(uint32_t address) {
    switch (address) {
    case 0x004b03e0: case 0x004b7790: /* lithtech */
    case 0x0100e580: case 0x01010e20: /* client */
    case 0x020ca050: case 0x020cdff0: /* cshell */
    case 0x03067b20: case 0x030685d0: /* object */
    case 0x0409e030: case 0x0409f040: /* d3d */
    case 0x06040c30: case 0x06041bd0: /* server */
        return 1;
    default: return 0;
    }
}

/* Swedish lithtech.exe local CServerMgr::Update(this, flags, absolute seconds).
 * The original performs one object/physics update per call. Feed it
 * intermediate timestamps when a rendered frame spans multiple 30 Hz
 * server ticks. Leave loading, paused worlds and clock resets to LithTech. */
static void update_server(RecompCpu *cpu, RecompFn update) {
    const uint32_t server = cpu->ecx, flags = guest_arg(cpu, 0);
    const float end = mem_rf32(cpu, cpu->esp + 8);
    const float offset = mem_rf32(cpu, server + 0x6a0);
    const float previous = mem_rf32(cpu, server + 0x6c0) - offset;
    const float elapsed = end - previous;
    if (!(flags & 1) && !mem_r32(cpu, server + 0x198) && !(mem_r32(cpu, server + 0x19c) & 1) &&
        elapsed > 1.0f / 30.0f && elapsed <= 1.0f) {
        unsigned steps = (unsigned)ceilf(elapsed * 30.0f);
        if (steps > 30u) steps = 30u;
        static int reported;
        if (!reported) {
            fprintf(stderr, "[simulation] %.1f ms across %u local server ticks\n", elapsed * 1000, steps);
            reported = 1;
        }
        for (unsigned i = 1; i < steps; ++i) {
            push32(cpu, 0);
            mem_wf32(cpu, cpu->esp, previous + elapsed * i / steps);
            push32(cpu, flags);
            push32(cpu, RECOMP_RETURN_SENTINEL);
            cpu->ecx = server;
            update(cpu);
            if (cpu->halted) return;
            if (!cpu->eax || mem_r32(cpu, 0x004dc69c) != server) {
                guest_return(cpu, 2, cpu->eax);
                return;
            }
            if (mem_r32(cpu, server + 0x198) || (mem_r32(cpu, server + 0x19c) & 1) ||
                mem_rf32(cpu, server + 0x6a0) != offset) break;
        }
    }
    cpu->ecx = server;
    update(cpu);
}

void recomp_call(RecompCpu *cpu, uint32_t address) {
    if (cpu->halted) return;
    cpu->call_count++;
    if (!(cpu->call_count & 4095)) guest_schedule();
    /* The Swedish renderer links MSVC's overlapping-copy routine with interior jump tables. */
    if (is_crt_memmove(address)) {
        uint32_t dst = guest_arg(cpu, 0), src = guest_arg(cpu, 1), len = guest_arg(cpu, 2);
        if (dst > cpu->mem_size || len > cpu->mem_size-dst || src > cpu->mem_size || len > cpu->mem_size-src) {
            recomp_unimplemented(cpu, address, "CRT memmove range");
            return;
        }
        memmove(cpu->mem+dst, cpu->mem+src, len);
        guest_return(cpu, 0, dst);
        return;
    }
    uint32_t slot = address - RECOMP_IAT_TRAMPOLINE_BASE;
    if (slot % 4 == 0 && slot / 4 < COUNT(imports)) {
        const char *name = imports[slot / 4];
        if (trace_api) fprintf(stderr, "[api] %s\n", name);
        if (win32_call(cpu, name)) return;
        fprintf(stderr, "Unimplemented import %s, caller return address 0x%08x\n",
                name, mem_r32(cpu, cpu->esp));
        cpu->halted = 1;
        return;
    }
    if (address >= RECOMP_COM_TRAMPOLINE_BASE && address < RECOMP_COM_TRAMPOLINE_BASE+2048) {
        recomp_com_dispatch(cpu,(address-RECOMP_COM_TRAMPOLINE_BASE)/4);
        return;
    }
    if (address >= BINK_CALL && bink_dispatch(cpu, address)) return;
    if (address >= 0xf2000000u && input_dispatch(cpu, address)) return;
    const RecompDispatchEntry *target = lookup(address);
    if (!target) {
        if (cpu->mem_size >= 4 && cpu->esp <= cpu->mem_size - 4)
            fprintf(stderr, "Guest return address 0x%08x\n", mem_r32(cpu, cpu->esp));
        recomp_unimplemented(cpu, address, "missing translated function");
        return;
    }
    uint32_t before_bp = cpu->ebp, before_sp = cpu->esp;
    if (address == 0x0048e750u) update_server(cpu, target->fn);
    else target->fn(cpu);
    if (trace_stack && address >= 0x04000000 && address < 0x05880000
        && (cpu->ebp != before_bp || cpu->esp < before_sp || cpu->esp - before_sp > 400)) {
        fprintf(stderr, "[stack] %08x sp %08x->%08x bp %08x->%08x\n",
                address, before_sp, cpu->esp, before_bp, cpu->ebp);
    }
}

static int load_images(RecompCpu *cpu) {
    for (size_t i = 0; i < COUNT(modules); ++i)
        if (!load_image(cpu, &modules[i])) return 0;
    return 1;
}

/* Exercise the same import and stack convention used by the game at level exit. */
static int test_free_library(RecompCpu *cpu, uint32_t module, int expected) {
    uint32_t sp = cpu->esp;
    push32(cpu, module);
    push32(cpu, RECOMP_RETURN_SENTINEL);
    return win32_call(cpu, "KERNEL32.dll!FreeLibrary") && !cpu->halted &&
           cpu->esp == sp && cpu->eax == (uint32_t)expected;
}

static int module_test(RecompCpu *cpu) {
    if (!test_free_library(cpu, 0, 0) || *guest_error() != 6) return 0;
    const char *name = "client.dll", *symbol = "GetClientShellVersion";
    uint32_t module = guest_module(cpu, name, 1);
    if (!module || !guest_export(module, symbol) || guest_module(cpu, name, 1) != module) return 0;
    if (!test_free_library(cpu, module, 1) || guest_module(cpu, name, 0) != module) return 0;
    if (!test_free_library(cpu, module, 1) || guest_module(cpu, name, 0) || guest_export(module, symbol)) return 0;
    if (!test_free_library(cpu, module, 0)) return 0;
    if (guest_module(cpu, name, 1) != module || !guest_export(module, symbol)) return 0;
    return test_free_library(cpu, module, 1);
}

static int shell_test(RecompCpu *cpu) {
    for (size_t i = 0; i < COUNT(shells); ++i) {
        const Shell *shell = &shells[i];
        cpu->eax = 0;
        push32(cpu, RECOMP_RETURN_SENTINEL);
        recomp_call(cpu, shell->version);
        if (cpu->halted || cpu->eax != 2 || cpu->esp != STACK_TOP) {
            fprintf(stderr, "%s version call failed\n", shell->name);
            return 0;
        }
        mem_w32(cpu, OUTPUT, 0);
        mem_w32(cpu, OUTPUT + 4, 0);
        push32(cpu, OUTPUT + 4);
        push32(cpu, OUTPUT);
        push32(cpu, RECOMP_RETURN_SENTINEL);
        recomp_call(cpu, shell->functions);
        if (cpu->halted || cpu->esp != STACK_TOP - 8) return 0;
        cpu->esp += 8;
        uint32_t create = mem_r32(cpu, OUTPUT), destroy = mem_r32(cpu, OUTPUT + 4);
        if (create == destroy || create - shell->base >= shell->size
            || destroy - shell->base >= shell->size || !lookup(create) || !lookup(destroy)) {
            fprintf(stderr, "%s invalid callbacks 0x%08x 0x%08x\n", shell->name, create, destroy);
            return 0;
        }
        printf("%s: ABI 2, callbacks 0x%08x and 0x%08x resolve\n", shell->name, create, destroy);
    }
    return 1;
}

int main(int argc, char **argv) {
#ifdef __ORBIS__
    extern int ps4_prepare_storage(void);
    if (!ps4_prepare_storage()) return 1;
    argc = 1; /* Console launch arguments belong to the system. */
#endif
    if (argc > 2 || (argc == 2 && strcmp(argv[1], "--shell-test") && strcmp(argv[1], "--module-test") && strcmp(argv[1], "--play") && strcmp(argv[1], "--startup"))) {
        fprintf(stderr, "Usage: %s [--play | --shell-test | --module-test | --startup]\n", argv[0]);
        return 2;
    }
    trace_api = getenv("ATLANTIS_TRACE_API") != NULL;
    trace_stack = getenv("ATLANTIS_TRACE_STACK") != NULL;
    RecompCpu cpu = {0};
    cpu.mem_size = MEMORY_SIZE;
#ifdef __ORBIS__
    DirectMemory guest;
    if (!direct_allocate(&guest,cpu.mem_size)) return 1;
    cpu.mem=guest.ptr;
    memset(cpu.mem,0,cpu.mem_size);
#else
    cpu.mem = calloc(1, cpu.mem_size);
#endif
    cpu.exit_code = 1;
    cpu.esp = STACK_TOP;
    cpu.eflags = 2;
    cpu.fp_cw = 0x037f;
    cpu.fs0 = 0xffffffffu;
    int success = 0;
    if (cpu.mem && load_images(&cpu)) {
        if (argc == 2 && !strcmp(argv[1], "--shell-test")) {
            success = shell_test(&cpu);
        } else if (argc == 2 && !strcmp(argv[1], "--module-test")) {
            success = module_test(&cpu);
        } else {
            push32(&cpu, RECOMP_RETURN_SENTINEL);
            recomp_call(&cpu, engine_entry);
            success = cpu.halted ? cpu.exit_code == 0 : cpu.esp == STACK_TOP;
        }
    }
#ifdef __ORBIS__
    direct_release(&guest);
#else
    free(cpu.mem);
#endif
    return success ? 0 : 1;
}
