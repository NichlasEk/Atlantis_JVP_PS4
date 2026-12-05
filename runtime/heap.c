#include "win32.h"

/* Guest pointers stay in the 32-bit arena. Keep allocation metadata on the host. */
typedef struct Block {
    uint32_t offset, capacity, requested, owner;
    struct Block *next;
} Block;

static Block *blocks;
static const uint32_t heap_start = 0x08000000;
enum { PROCESS_HEAP = 1, VIRTUAL = 0xffffffffu };
static unsigned char heaps[256] = {0, 1};

static Block *find_block(uint32_t address, uint32_t owner) {
    for (Block *b = blocks; b; b = b->next)
        if (b->offset == address && b->owner == owner) return b;
    return NULL;
}

static Block *split(Block *b, uint32_t length) {
    Block *tail = calloc(1, sizeof(*tail));
    if (!tail) return NULL;
    tail->offset = b->offset + length;
    tail->capacity = b->capacity - length;
    tail->next = b->next;
    b->capacity = length;
    b->next = tail;
    return tail;
}

static uint32_t allocate(RecompCpu *cpu, uint32_t size, uint32_t owner, uint32_t align, int zero) {
    uint64_t need = ((uint64_t)(size ? size : 1) + 15) & ~15ull;
    if (!blocks) {
        blocks = calloc(1, sizeof(*blocks));
        if (!blocks) return 0;
        blocks->offset = heap_start;
        blocks->capacity = cpu->mem_size - heap_start;
    }
    for (Block *b = blocks; b; b = b->next) {
        uint32_t padding = -b->offset & (align - 1);
        if (b->owner || padding + need > b->capacity) continue;
        if (padding && !(b = split(b, padding))) return 0;
        if (need < b->capacity && !split(b, (uint32_t)need)) return 0;
        b->requested = size;
        b->owner = owner;
        if (zero) memset(cpu->mem + b->offset, 0, size);
        return b->offset;
    }
    return 0;
}

static void coalesce(void) {
    for (Block *b = blocks; b && b->next;) {
        if (!b->owner && !b->next->owner) {
            Block *tail = b->next;
            b->capacity += tail->capacity;
            b->next = tail->next;
            free(tail);
        } else b = b->next;
    }
}

uint32_t recomp_heap_alloc(RecompCpu *cpu, uint32_t size, int zero_init) {
    return allocate(cpu, size, PROCESS_HEAP, 16, zero_init);
}

void recomp_heap_free(RecompCpu *cpu, uint32_t address) {
    (void)cpu;
    Block *b = find_block(address, PROCESS_HEAP);
    if (b) { b->owner = 0; coalesce(); }
}

int heap_call(RecompCpu *cpu, const char *name) {
    if (!strcmp(name, "GetProcessHeap")) return guest_return(cpu, 0, PROCESS_HEAP);
    if (!strcmp(name, "HeapCreate")) {
        unsigned id = 2;
        while (id < sizeof(heaps) && heaps[id]) ++id;
        if (id == sizeof(heaps)) return guest_return(cpu, 3, 0);
        heaps[id] = 1;
        return guest_return(cpu, 3, id);
    }
    if (!strcmp(name, "VirtualAlloc")) {
        uint32_t address = guest_arg(cpu, 0), size = guest_arg(cpu, 1);
        uint32_t flags = guest_arg(cpu, 2);
        if (!size) return guest_return(cpu, 4, 0);
        if (!address && (flags & 0x3000))
            return guest_return(cpu, 4, allocate(cpu, size, VIRTUAL, 65536, 1));
        for (Block *b = blocks; b; b = b->next)
            if (b->owner == VIRTUAL && address >= b->offset &&
                (uint64_t)address + size <= (uint64_t)b->offset + b->capacity)
                return guest_return(cpu, 4, address);
        return guest_return(cpu, 4, 0);
    }
    if (!strcmp(name, "VirtualFree")) {
        uint32_t at = guest_arg(cpu, 0), size = guest_arg(cpu, 1), flags = guest_arg(cpu, 2);
        if (flags == 0x8000 && !size) {
            Block *b = find_block(at, VIRTUAL);
            if (!b) return guest_return(cpu, 3, 0);
            b->owner = 0;
            coalesce();
            return guest_return(cpu, 3, 1);
        }
        for (Block *b = blocks; b; b = b->next)
            if (flags == 0x4000 && b->owner == VIRTUAL && at >= b->offset &&
                (uint64_t)at + size <= (uint64_t)b->offset + b->capacity) {
                memset(cpu->mem + at, 0, size);
                return guest_return(cpu, 3, 1);
            }
        return guest_return(cpu, 3, 0);
    }
    if (strncmp(name, "Heap", 4)) return 0;
    uint32_t owner = guest_arg(cpu, 0);
    if (!owner || owner >= sizeof(heaps) || !heaps[owner]) return 0;
    if (!strcmp(name, "HeapDestroy")) {
        if (owner == PROCESS_HEAP) return guest_return(cpu, 1, 0);
        for (Block *b = blocks; b; b = b->next) if (b->owner == owner) b->owner = 0;
        heaps[owner] = 0;
        coalesce();
        return guest_return(cpu, 1, 1);
    }
    uint32_t flags = guest_arg(cpu, 1), value = guest_arg(cpu, 2);
    if (!strcmp(name, "HeapAlloc"))
        return guest_return(cpu, 3, allocate(cpu, value, owner, 16, flags & 8));
    Block *b = find_block(value, owner);
    if (!strcmp(name, "HeapSize")) return guest_return(cpu, 3, b ? b->requested : UINT32_MAX);
    if (!strcmp(name, "HeapValidate")) return guest_return(cpu, 3, !value || b);
    if (!strcmp(name, "HeapFree")) {
        if (!b) return guest_return(cpu, 3, !value);
        b->owner = 0;
        coalesce();
        return guest_return(cpu, 3, 1);
    }
    if (!strcmp(name, "HeapReAlloc")) {
        uint32_t size = guest_arg(cpu, 3);
        if (!b) return guest_return(cpu, 4, 0);
        if (size <= b->capacity) {
            if ((flags & 8) && size > b->requested)
                memset(cpu->mem + value + b->requested, 0, size - b->requested);
            b->requested = size;
            return guest_return(cpu, 4, value);
        }
        uint32_t replacement = flags & 16 ? 0 : allocate(cpu, size, owner, 16, flags & 8);
        if (replacement) {
            memcpy(cpu->mem + replacement, cpu->mem + value, b->requested);
            b->owner = 0;
            coalesce();
        }
        return guest_return(cpu, 4, replacement);
    }
    return 0;
}
