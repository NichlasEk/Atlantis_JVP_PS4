#include "win32.h"
#include <iconv.h>

static uint32_t child(RecompCpu *cpu, uint32_t table, uint32_t dir, uint32_t id) {
    unsigned count = mem_r16(cpu, dir + 12) + mem_r16(cpu, dir + 14);
    for (unsigned i = 0; i < count; ++i) {
        uint32_t entry = dir + 16 + 8*i;
        uint32_t name = mem_r32(cpu, entry);
        if (name == id || id == UINT32_MAX)
            return table + (mem_r32(cpu, entry + 4) & 0x7fffffffu);
    }
    return 0;
}

static uint32_t find_resource(RecompCpu *cpu, uint32_t module, uint32_t type, uint32_t id) {
    if (!module) module = 0x00400000;
    if (module > cpu->mem_size - 256 || mem_r16(cpu, module) != 0x5a4d) return 0;
    uint32_t opt = module + mem_r32(cpu, module + 60) + 24;
    uint32_t rva = mem_r32(cpu, opt + 112);
    if (!rva) return 0;
    uint32_t table = module + rva;
    uint32_t types = child(cpu, table, table, type);
    uint32_t ids = types ? child(cpu, table, types, id) : 0;
    return ids ? child(cpu, table, ids, UINT32_MAX) : 0;
}

int resource_call(RecompCpu *cpu, const char *name) {
    uint32_t module = guest_arg(cpu, 0);
    if (!module) module = 0x00400000;
    if (!strcmp(name, "LoadStringA")) {
        uint32_t id = guest_arg(cpu, 1), buf = guest_arg(cpu, 2), size = guest_arg(cpu, 3);
        uint32_t entry = find_resource(cpu, module, 6, 1 + (id >> 4));
        if (!entry || !size || !buf) return guest_return(cpu, 4, 0);
        uint32_t pos = module + mem_r32(cpu, entry);
        for (unsigned i = 0; i < (id & 15); ++i) pos += 2 + mem_r16(cpu, pos)*2;
        size_t inleft = mem_r16(cpu, pos)*2, outleft = size - 1;
        char *in = (char *)cpu->mem + pos + 2, *out = (char *)cpu->mem + buf;
        iconv_t conv = iconv_open("CP1252", "UTF-16LE");
        if (conv == (iconv_t)-1) return guest_return(cpu, 4, 0);
        iconv(conv, &in, &inleft, &out, &outleft);
        iconv_close(conv);
        *out = 0;
        return guest_return(cpu, 4, size - 1 - outleft);
    }
    if (!strcmp(name, "FindResourceA"))
        return guest_return(cpu, 3, find_resource(cpu, module, guest_arg(cpu, 2), guest_arg(cpu, 1)));
    if (!strcmp(name, "LoadResource") || !strcmp(name, "SizeofResource")) {
        uint32_t entry = guest_arg(cpu, 1);
        uint32_t result = entry && entry < cpu->mem_size - 16 ?
            (!strcmp(name, "LoadResource") ? module + mem_r32(cpu, entry) : mem_r32(cpu, entry + 4)) : 0;
        return guest_return(cpu, 2, result);
    }
    if (!strcmp(name, "LockResource")) return guest_return(cpu, 1, guest_arg(cpu, 0));
    return 0;
}
