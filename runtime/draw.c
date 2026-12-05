#include "recomp_cpu.h"
#include "recomp_hal.h"
#include "dxt.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static inline uint32_t arg32(const RecompCpu *cpu, int idx) {
    return mem_r32(cpu, cpu->esp + 4u + (uint32_t)idx * 4u);
}
static inline void stdcall_ret(RecompCpu *cpu, int nargs, uint32_t ret_val) {
    cpu->eax = ret_val;
    cpu->esp += 4u + (uint32_t)nargs * 4u;
}

enum {
    IFACE_DDRAW7  = 0,
    IFACE_D3D7    = 1,
    IFACE_D3DDEV7 = 2,
    IFACE_DDSURF7 = 3,
    IFACE_CLIPPER = 4,
    IFACE_VERTEXBUFFER = 5,
    IFACE_COUNT = 6
};
#define COM_SLOTS_PER_IFACE 64u
static uint32_t g_vtables[IFACE_COUNT];
static uint32_t g_primary_backbuf = 0;
static uint32_t g_primary_surf = 0;
static uint32_t render_target;
static uint32_t display_bits = 16;
#ifdef __ORBIS__
/* While the menu is presented from system memory, its texture is only
 * needed when composition returns to Mesa. */
static uint32_t cpu_menu_surface;
#endif

static void describe_display_mode(RecompCpu *cpu, uint32_t ddsd, uint32_t w, uint32_t h, uint32_t bits) {
    memset(cpu->mem + ddsd, 0, 124);
    mem_w32(cpu, ddsd + 0, 124);
    mem_w32(cpu, ddsd + 4, 0x0000100Eu);
    mem_w32(cpu, ddsd + 8, h);
    mem_w32(cpu, ddsd + 12, w);
    mem_w32(cpu, ddsd + 16, w * (bits / 8u));
    mem_w32(cpu, ddsd + 72, 32);
    mem_w32(cpu, ddsd + 76, 0x40u);
    mem_w32(cpu, ddsd + 84, bits);
    if (bits == 32) {
        mem_w32(cpu, ddsd + 88, 0x00FF0000u);
        mem_w32(cpu, ddsd + 92, 0x0000FF00u);
        mem_w32(cpu, ddsd + 96, 0x000000FFu);
    } else {
        mem_w32(cpu, ddsd + 88, 0xF800u);
        mem_w32(cpu, ddsd + 92, 0x07E0u);
        mem_w32(cpu, ddsd + 96, 0x001Fu);
    }
}


static uint32_t make_com_object(RecompCpu *cpu, uint32_t iface_id, uint32_t extra_bytes) {
    if (g_vtables[iface_id] == 0) {
        uint32_t vt = recomp_heap_alloc(cpu, COM_SLOTS_PER_IFACE * 4u, 1);
        for (uint32_t i = 0; i < COM_SLOTS_PER_IFACE; ++i) {
            uint32_t com_idx = iface_id * COM_SLOTS_PER_IFACE + i;
            mem_w32(cpu, vt + i * 4u, RECOMP_COM_TRAMPOLINE_BASE + com_idx * 4u);
        }
        g_vtables[iface_id] = vt;
    }
    uint32_t obj = recomp_heap_alloc(cpu, 16u + extra_bytes, 1);
    mem_w32(cpu, obj, g_vtables[iface_id]);
    mem_w32(cpu, obj + 4, 1u); /* initial refcount */
    return obj;
}

/* --------------------------------------------------------------------------
 * Texture pixel conversion (16/32-bit DDPIXELFORMAT -> RGBA8888)
 * -------------------------------------------------------------------------- */
static void upload_surface_to_hal(RecompCpu *cpu, uint32_t surf) {
#ifdef __ORBIS__
    if (surf == cpu_menu_surface) return;
#endif
    uint32_t w = mem_r32(cpu, surf + 16);
    uint32_t h = mem_r32(cpu, surf + 20);
    uint32_t pitch = mem_r32(cpu, surf + 24);
    uint32_t pixels = mem_r32(cpu, surf + 28);
    uint32_t tex_id = mem_r32(cpu, surf + 68);
    if (!pixels || !tex_id || w == 0 || h == 0 || w > 2048 || h > 2048) return;

    uint32_t bpp   = mem_r32(cpu, surf + 36 + 12);
    uint32_t rmask = mem_r32(cpu, surf + 36 + 16);
    uint32_t gmask = mem_r32(cpu, surf + 36 + 20);
    uint32_t bmask = mem_r32(cpu, surf + 36 + 24);
    uint32_t amask = mem_r32(cpu, surf + 36 + 28);
    uint32_t has_ck = mem_r32(cpu, surf + 72);
    uint32_t ck_lo  = mem_r32(cpu, surf + 76);
    uint32_t ck_hi  = mem_r32(cpu, surf + 80);

    /* The HAL copies synchronously. Reuse staging memory across movie frames. */
    static uint8_t *rgba;
    static size_t capacity;
    size_t bytes=(size_t)w*h*4;
    if (bytes>capacity) {
        uint8_t *buffer=realloc(rgba,bytes);
        if (!buffer) return;
        rgba=buffer;
        capacity=bytes;
    }

    uint32_t fourcc = mem_r32(cpu, surf + 44);
    if (dxt_block_size(fourcc)) {
        dxt_decode_image(fourcc, cpu->mem + pixels, pitch, w, h, rgba);
        hal_upload_texture(tex_id, w, h, rgba);
        return;
    }
    for (uint32_t y = 0; y < h; ++y) {
        const uint8_t *row = cpu->mem + pixels + y * pitch;
        uint8_t *dst = rgba + (size_t)y * (size_t)w * 4u;
        if (bpp == 16) {
            for (uint32_t x = 0; x < w; ++x) {
                uint16_t p;
                memcpy(&p, row + x * 2u, 2);
                uint8_t r, g, b, a = 255;
                if (rmask == 0xF800u && gmask == 0x07E0u) {
                    /* RGB565 */
                    r = (uint8_t)(((p >> 11) & 0x1Fu) * 255u / 31u);
                    g = (uint8_t)(((p >> 5) & 0x3Fu) * 255u / 63u);
                    b = (uint8_t)((p & 0x1Fu) * 255u / 31u);
                } else if (rmask == 0x0F00u && amask == 0xF000u) {
                    /* ARGB4444 */
                    a = (uint8_t)(((p >> 12) & 0xFu) * 17u);
                    r = (uint8_t)(((p >> 8) & 0xFu) * 17u);
                    g = (uint8_t)(((p >> 4) & 0xFu) * 17u);
                    b = (uint8_t)((p & 0xFu) * 17u);
                } else {
                    /* ARGB1555 / XRGB1555 */
                    a = amask ? ((p & 0x8000u) ? 255u : 0u) : 255u;
                    r = (uint8_t)(((p >> 10) & 0x1Fu) * 255u / 31u);
                    g = (uint8_t)(((p >> 5) & 0x1Fu) * 255u / 31u);
                    b = (uint8_t)((p & 0x1Fu) * 255u / 31u);
                }
                dst[x * 4u + 0] = r;
                dst[x * 4u + 1] = g;
                dst[x * 4u + 2] = b;
                dst[x * 4u + 3] = has_ck && p >= ck_lo && p <= ck_hi ? 0 : a;
            }
        } else {
            for (uint32_t x = 0; x < w; ++x) {
                uint32_t p;
                memcpy(&p, row + x * 4u, 4);
                dst[x * 4u + 0] = (uint8_t)((p >> 16) & 0xFFu);
                dst[x * 4u + 1] = (uint8_t)((p >> 8) & 0xFFu);
                dst[x * 4u + 2] = (uint8_t)(p & 0xFFu);
                uint8_t alpha = amask ? (uint8_t)(p >> 24) : 255u;
                dst[x * 4u + 3] = has_ck && p >= ck_lo && p <= ck_hi ? 0 : alpha;
            }
        }
    }

    hal_upload_texture(tex_id, (int)w, (int)h, rgba);
}

#ifdef __ORBIS__
static void finish_cpu_menu(RecompCpu *cpu) {
    uint32_t surface = cpu_menu_surface;
    if (surface) {
        cpu_menu_surface = 0;
        upload_surface_to_hal(cpu, surface);
    }
}
#endif

static void draw_backbuffer(RecompCpu *cpu, uint32_t surface) {
#ifdef __ORBIS__
    /* A completed 2D menu already exists in system memory. Scale its pixels
     * directly instead of sampling a fullscreen quad in software Mesa. */
    if (cpu_menu_surface != surface) finish_cpu_menu(cpu);
    int bits = mem_r32(cpu, surface + 32);
    uint32_t pixels = mem_r32(cpu, surface + 28);
    uint32_t red = mem_r32(cpu, surface + 52), green = mem_r32(cpu, surface + 56);
    if (pixels && !mem_r32(cpu, surface + 44) &&
        ((bits == 16 && red == 0xf800 && green == 0x7e0) ||
         (bits == 32 && red == 0xff0000 && green == 0xff00)) &&
        hal_draw_menu_pixels(cpu->mem + pixels, mem_r32(cpu, surface + 16),
                             mem_r32(cpu, surface + 20), mem_r32(cpu, surface + 24), bits)) {
        cpu_menu_surface = surface;
        return;
    }
    finish_cpu_menu(cpu);
#endif
    hal_draw_backbuffer_2d(mem_r32(cpu, surface + 68));
}

/* Decode D3D7 FVF pre-transformed vertices into HalVertex[] */
static HalVertex *g_vbuf = NULL;
static uint32_t   g_vbuf_cap = 0;

static void dispatch_draw(RecompCpu *cpu, uint32_t ptype, uint32_t fvf,
                          uint32_t vptr, uint32_t vcnt,
                          uint32_t iptr, uint32_t icnt) {
    if (!vptr || vcnt == 0 || vcnt > 65536u) return;
#ifdef __ORBIS__
    finish_cpu_menu(cpu);
#endif
    /* Only XYZRHW (0x004) or XYZ (0x002) supported here */
    uint32_t pos_type = fvf & 0x0Eu;
    uint32_t stride = (pos_type == 0x04u) ? 16u : 12u;
    if (fvf & 0x10u) stride += 12u; /* NORMAL */
    uint32_t off_diff = stride;
    if (fvf & 0x40u) stride += 4u;  /* DIFFUSE */
    uint32_t off_spec = stride;
    if (fvf & 0x80u) stride += 4u;  /* SPECULAR */
    uint32_t off_tex = stride;
    uint32_t ntex = (fvf >> 8) & 0xFu;
    stride += ntex * 8u;

    if (vcnt > g_vbuf_cap) {
        g_vbuf_cap = vcnt + 256u;
        g_vbuf = (HalVertex *)realloc(g_vbuf, g_vbuf_cap * sizeof(HalVertex));
    }
    if (!g_vbuf) return;

    for (uint32_t i = 0; i < vcnt; ++i) {
        uint32_t va = vptr + i * stride;
        HalVertex *v = &g_vbuf[i];
        v->x = mem_rf32(cpu, va + 0);
        v->y = mem_rf32(cpu, va + 4);
        v->z = mem_rf32(cpu, va + 8);
        v->rhw = (pos_type == 0x04u) ? mem_rf32(cpu, va + 12) : 1.0f;
        v->diffuse = (fvf & 0x40u) ? mem_r32(cpu, va + off_diff) : 0xFFFFFFFFu;
        v->specular = (fvf & 0x80u) ? mem_r32(cpu, va + off_spec) : 0xFFFFFFFFu;
        if (ntex >= 1u) {
            v->u = mem_rf32(cpu, va + off_tex + 0);
            v->v = mem_rf32(cpu, va + off_tex + 4);
        } else {
            v->u = 0.0f;
            v->v = 0.0f;
        }
        if (ntex >= 2u) {
            v->u2 = mem_rf32(cpu, va + off_tex + 8);
            v->v2 = mem_rf32(cpu, va + off_tex + 12);
        } else {
            v->u2 = 0.0f;
            v->v2 = 0.0f;
        }
    }

    const uint16_t *idx = (iptr && icnt > 0) ? (const uint16_t *)(cpu->mem + iptr) : NULL;
    hal_draw_tlverts(ptype, g_vbuf, vcnt, idx, icnt);
}

/* --------------------------------------------------------------------------
 * Win32 COM / DirectDraw / DirectInput factory entry points
 * -------------------------------------------------------------------------- */
uint32_t recomp_ddraw_enumerate_a(RecompCpu *cpu, uint32_t cb, uint32_t ctx) {
    if (cb) {
        uint32_t desc = recomp_heap_alloc(cpu, 32, 1);
        uint32_t name = recomp_heap_alloc(cpu, 32, 1);
        strcpy((char *)(cpu->mem + desc), "Primary Display Driver");
        strcpy((char *)(cpu->mem + name), "display");
        push32(cpu, ctx); push32(cpu, name); push32(cpu, desc); push32(cpu, 0u);
        push32(cpu, RECOMP_RETURN_SENTINEL);
        recomp_call(cpu, cb);
    }
    return 0;
}

uint32_t recomp_ddraw_enumerate_ex_a(RecompCpu *cpu, uint32_t cb, uint32_t ctx, uint32_t flags) {
    (void)flags;
    if (cb) {
        uint32_t desc = recomp_heap_alloc(cpu, 32, 1);
        uint32_t name = recomp_heap_alloc(cpu, 32, 1);
        strcpy((char *)(cpu->mem + desc), "Primary Display Driver");
        strcpy((char *)(cpu->mem + name), "display");
        push32(cpu, 0u); push32(cpu, ctx); push32(cpu, name); push32(cpu, desc); push32(cpu, 0u);
        push32(cpu, RECOMP_RETURN_SENTINEL);
        recomp_call(cpu, cb);
    }
    return 0;
}

uint32_t recomp_ddraw_create_ex(RecompCpu *cpu, uint32_t guid, uint32_t ppdd, uint32_t iid, uint32_t unk) {
    (void)guid; (void)iid; (void)unk;
    uint32_t dd = make_com_object(cpu, IFACE_DDRAW7, 64);
    if (ppdd) mem_w32(cpu, ppdd, dd);
    return 0;
}

/* BltFast can convert a compressed staging surface to the RGB format
 * selected by the engine when direct S3TC textures are disabled. */
static void blit_dxt_to_rgb(RecompCpu *cpu, uint32_t dst, int dx, int dy,
                            uint32_t src, int sx, int sy, int w, int h) {
    unsigned sw = mem_r32(cpu,src+16), sh = mem_r32(cpu,src+20);
    unsigned bytes = mem_r32(cpu,dst+32)/8;
    if (sw > 2048 || sh > 2048 || (bytes != 2 && bytes != 4)) return;
    uint8_t *rgba = malloc((size_t)sw*sh*4);
    if (!rgba) return;
    dxt_decode_image(mem_r32(cpu,src+44),cpu->mem+mem_r32(cpu,src+28),
                     mem_r32(cpu,src+24),sw,sh,rgba);
    uint32_t channel[4][256];
    for (unsigned c = 0; c < 4; ++c) {
        uint32_t mask = mem_r32(cpu,dst+52+4*c);
        unsigned shift = mask ? __builtin_ctz(mask) : 0;
        for (unsigned v = 0; v < 256; ++v)
            channel[c][v] = ((v*(mask >> shift)+127)/255) << shift;
    }
    unsigned pitch = mem_r32(cpu,dst+24);
    uint8_t *out = cpu->mem+mem_r32(cpu,dst+28) + dy*pitch + dx*bytes;
    for (int y = 0; y < h; ++y) {
        const uint8_t *in = rgba + ((sy+y)*sw+sx)*4;
        for (int x = 0; x < w; ++x, in += 4) {
            uint32_t pixel = channel[0][in[0]] | channel[1][in[1]] |
                             channel[2][in[2]] | channel[3][in[3]];
            memcpy(out+x*bytes,&pixel,bytes);
        }
        out += pitch;
    }
    free(rgba);
    upload_surface_to_hal(cpu,dst);
}

/* DDBLTFX is the guest's 32-bit structure. dwFillColor is in the
 * destination pixel format at offset 80. The menu uses fills between pages. */
static void fill_surface_rect(RecompCpu *cpu, uint32_t dst, uint32_t rect, uint32_t pixel) {
    int width = mem_r32(cpu, dst + 16), height = mem_r32(cpu, dst + 20);
    int left = 0, top = 0, right = width, bottom = height;
    if (rect) {
        left = (int32_t)mem_r32(cpu, rect);
        top = (int32_t)mem_r32(cpu, rect + 4);
        right = (int32_t)mem_r32(cpu, rect + 8);
        bottom = (int32_t)mem_r32(cpu, rect + 12);
        if (left < 0) left = 0;
        if (top < 0) top = 0;
        if (right > width) right = width;
        if (bottom > height) bottom = height;
    }
    unsigned bytes = mem_r32(cpu, dst + 32) / 8;
    uint32_t pixels = mem_r32(cpu, dst + 28), pitch = mem_r32(cpu, dst + 24);
    if (!pixels || bytes < 1 || bytes > 4 || mem_r32(cpu, dst + 44) ||
        left >= right || top >= bottom) return;
    uint8_t *row = cpu->mem + pixels + top * pitch + left * bytes;
    size_t size = (size_t)(right-left) * bytes;
    if (!pixel) memset(row, 0, size);
    else for (int x = 0; x < right-left; ++x) memcpy(row + x * bytes, &pixel, bytes);
    for (int y = top + 1; y < bottom; ++y) memcpy(row + (y-top) * pitch, row, size);
    upload_surface_to_hal(cpu, dst);
    if (dst == render_target)
        hal_blit_to_scene(mem_r32(cpu,dst+68), left,top,left,top,right-left,bottom-top,width,height,0);
}

static void blit_surface_rect(RecompCpu *cpu, uint32_t dst, int dx, int dy,
                              uint32_t src, int sx, int sy, int w, int h, int keyed) {
    if (!dst || !src) return;
    int dw = (int)mem_r32(cpu, dst + 16), dh = (int)mem_r32(cpu, dst + 20);
    int sw = (int)mem_r32(cpu, src + 16), sh = (int)mem_r32(cpu, src + 20);
    uint32_t dp = mem_r32(cpu, dst + 24), sp = mem_r32(cpu, src + 24);
    uint32_t dpx = mem_r32(cpu, dst + 28), spx = mem_r32(cpu, src + 28);
    uint32_t bpp = mem_r32(cpu, dst + 32) / 8u;
    if (!dpx || !spx) return;
    if (w <= 0) w = sw;
    if (h <= 0) h = sh;
    if (dx < 0) { sx -= dx; w += dx; dx = 0; }
    if (dy < 0) { sy -= dy; h += dy; dy = 0; }
    if (sx < 0) { dx -= sx; w += sx; sx = 0; }
    if (sy < 0) { dy -= sy; h += sy; sy = 0; }
    if (dx + w > dw) w = dw - dx;
    if (dy + h > dh) h = dh - dy;
    if (sx + w > sw) w = sw - sx;
    if (sy + h > sh) h = sh - sy;
    if (w <= 0 || h <= 0) return;
    uint32_t src_format = mem_r32(cpu,src+44), dst_format = mem_r32(cpu,dst+44);
    unsigned block = dxt_block_size(src_format);
    if (block && src_format == dst_format) {
        if ((sx|sy|dx|dy)&3) return;
        for (int row = 0; row < (h+3)/4; ++row)
            memmove(cpu->mem+dpx+(dy/4+row)*dp+(dx/4)*block,
                    cpu->mem+spx+(sy/4+row)*sp+(sx/4)*block, ((w+3)/4)*block);
        upload_surface_to_hal(cpu,dst);
        return;
    }
    if (block && !dst_format) {
        blit_dxt_to_rgb(cpu,dst,dx,dy,src,sx,sy,w,h);
        return;
    }
    if (!bpp || bpp>4 || block || dst_format || bpp!=mem_r32(cpu,src+32)/8u) return;
    keyed = keyed && mem_r32(cpu, src + 72);
    int on_scene = dst == render_target && hal_blit_to_scene(mem_r32(cpu,src+68),
                         dx,dy,sx,sy,w,h,sw,sh,keyed);
    uint32_t low = mem_r32(cpu,src+76), high = mem_r32(cpu,src+80);
    for (int y = 0; y < h; ++y) {
        uint8_t *to = cpu->mem + dpx + (dy+y)*dp + dx*bpp;
        const uint8_t *from = cpu->mem + spx + (sy+y)*sp + sx*bpp;
        if (!keyed) {
            memmove(to,from,(size_t)w*bpp);
        } else {
            for (int x=0; x<w; ++x) {
                uint32_t pixel=0;
                memcpy(&pixel,from+x*bpp,bpp);
                if (pixel<low || pixel>high) memcpy(to+x*bpp,from+x*bpp,bpp);
            }
        }
    }
    if (!on_scene) upload_surface_to_hal(cpu, dst);
}

static uint32_t create_surface_obj(RecompCpu *cpu, uint32_t w, uint32_t h, uint32_t bpp, uint32_t fourcc) {
    if (w == 0) w = 640;
    if (h == 0) h = 480;
    if (!bpp && !fourcc) bpp = 16;
    unsigned block = dxt_block_size(fourcc);
    uint64_t pitch = block ? (((uint64_t)w+3)/4)*block : (uint64_t)w*(bpp/8);
    uint64_t rows = block ? ((uint64_t)h+3)/4 : h;
    if (!pitch || pitch > cpu->mem_size/rows) return 0;
    uint32_t pixels = recomp_heap_alloc(cpu, pitch * rows, 1);
    if (!pixels) return 0;
    uint32_t obj = make_com_object(cpu, IFACE_DDSURF7, 96);
    if (!obj) { recomp_heap_free(cpu,pixels); return 0; }
    mem_w32(cpu, obj + 16, w);
    mem_w32(cpu, obj + 20, h);
    mem_w32(cpu, obj + 24, pitch);
    mem_w32(cpu, obj + 28, pixels);
    mem_w32(cpu, obj + 32, bpp);
    mem_w32(cpu, obj + 68, hal_alloc_texture_id());
    return obj;
}

/* The parent owns one reference to its next mip level. GetAttachedSurface
 * gives the caller a separate reference, as DirectDraw does. */
enum { NEXT_MIP = 96, MIP_LEVELS = 100, SURFACE_CAPS = 104 };
static uint32_t release_surface(RecompCpu *cpu, uint32_t surf) {
    uint32_t refs = mem_r32(cpu, surf + 4);
    if (!refs) return 0;
    mem_w32(cpu, surf + 4, --refs);
    if (refs || surf == g_primary_backbuf || surf == g_primary_surf) return refs;
#ifdef __ORBIS__
    if (surf == cpu_menu_surface) cpu_menu_surface = 0;
#endif
    uint32_t child = mem_r32(cpu, surf + NEXT_MIP);
    if (child) release_surface(cpu, child);
    hal_free_texture_id(mem_r32(cpu, surf + 68));
    recomp_heap_free(cpu, mem_r32(cpu, surf + 28));
    recomp_heap_free(cpu, surf);
    return 0;
}

/* A device holds a surface reference for its current render target. */
static void set_render_target(RecompCpu *cpu, uint32_t device, uint32_t target) {
    uint32_t previous = mem_r32(cpu, device + 16);
    if (target) mem_w32(cpu, target + 4, mem_r32(cpu, target + 4) + 1);
    mem_w32(cpu, device + 16, target);
    if (previous) release_surface(cpu, previous);
    render_target = target;
    if (target) {
        uint32_t w = mem_r32(cpu, target + 16), h = mem_r32(cpu, target + 20);
        memset(cpu->mem + device + 20, 0, 24);
        mem_w32(cpu, device + 28, w);
        mem_w32(cpu, device + 32, h);
        mem_wf32(cpu, device + 40, 1.0f);
        /* LithTech also renders to a windowed back buffer without SetDisplayMode. */
        hal_set_render_size(w, h);
    }
}

/* --------------------------------------------------------------------------
 * COM vtable method dispatch
 * -------------------------------------------------------------------------- */
void recomp_com_dispatch(RecompCpu *cpu, uint32_t com_index) {
    uint32_t iface = com_index / COM_SLOTS_PER_IFACE;
    uint32_t slot  = com_index % COM_SLOTS_PER_IFACE;
    uint32_t self  = arg32(cpu, 0);

    if (getenv("ATLANTIS_TRACE_DRAW"))
        fprintf(stderr, "[graphics] iface=%u slot=%u ret=%08x\n",iface,slot,mem_r32(cpu,cpu->esp));
    {
        if (slot == 1) { /* AddRef */
            uint32_t rc = mem_r32(cpu, self + 4) + 1u;
            mem_w32(cpu, self + 4, rc);
            stdcall_ret(cpu, 1, rc);
            return;
        }
        if (slot == 2) { /* Release */
            uint32_t rc;
            if (iface == IFACE_DDSURF7) {
                rc = release_surface(cpu, self);
            } else {
                rc = mem_r32(cpu, self + 4);
                if (rc && !--rc && iface == IFACE_D3DDEV7) set_render_target(cpu,self,0);
                mem_w32(cpu, self + 4, rc);
            }
            stdcall_ret(cpu, 1, rc);
            return;
        }
    }

    if (iface == IFACE_VERTEXBUFFER) {
        if (slot==3) {
            mem_w32(cpu,arg32(cpu,2),mem_r32(cpu,self+32));
            if (arg32(cpu,3)) mem_w32(cpu,arg32(cpu,3),mem_r32(cpu,self+36));
            stdcall_ret(cpu,4,0); return;
        }
        if (slot==4) { stdcall_ret(cpu,1,0); return; }
        if (slot==6) { memcpy(cpu->mem+arg32(cpu,1),cpu->mem+self+16,16); stdcall_ret(cpu,2,0); return; }
        if (slot==7) { stdcall_ret(cpu,3,0); return; }
    }
    if (iface == IFACE_CLIPPER) {
        if (slot == 8) { mem_w32(cpu,self+16,arg32(cpu,2)); stdcall_ret(cpu,3,0); return; }
        if (slot == 4) { mem_w32(cpu,arg32(cpu,1),mem_r32(cpu,self+16)); stdcall_ret(cpu,2,0); return; }
    }
    /* ---- IDirectDraw7 ---- */
    if (iface == IFACE_DDRAW7) {
        switch (slot) {
            case 0: {
                uint32_t riid = arg32(cpu, 1), ppv = arg32(cpu, 2);
                uint32_t d0 = riid ? mem_r32(cpu, riid) : 0u;
                if (getenv("ATLANTIS_TRACE_DRAW")) fprintf(stderr, "[draw QI] %08x\n", d0);
                uint32_t out_obj = (d0 == 0x6C14DB80u || d0 == 0xB3A6F3E0u || d0 == 0x9C59509Au || d0 == 0x15E65EC0u)
                                   ? self : make_com_object(cpu, IFACE_D3D7, 64);
                if (ppv) mem_w32(cpu, ppv, out_obj);
                stdcall_ret(cpu, 3, 0);
                return;
            }
            case 4: {
                uint32_t clip = make_com_object(cpu,IFACE_CLIPPER,4);
                mem_w32(cpu,arg32(cpu,2),clip);
                stdcall_ret(cpu,4,0); return;
            }
            case 6: {
                uint32_t pdesc = arg32(cpu, 1), ppsurf = arg32(cpu, 2);
                uint32_t h = pdesc ? mem_r32(cpu, pdesc + 8) : 480;
                uint32_t w = pdesc ? mem_r32(cpu, pdesc + 12) : 640;
                uint32_t bpp = (pdesc && mem_r32(cpu, pdesc + 84)) ? mem_r32(cpu, pdesc + 84) : 16;
                uint32_t caps = pdesc ? mem_r32(cpu, pdesc + 104) : 0;
                if (caps & 0x200u) {
                    int width, height;
                    hal_game_size(&width, &height);
                    w = width;
                    h = height;
                    bpp = display_bits;
                }
                uint32_t fourcc = pdesc && (mem_r32(cpu,pdesc+76)&4) ? mem_r32(cpu,pdesc+80) : 0;
                if (fourcc && !dxt_block_size(fourcc)) { stdcall_ret(cpu,4,0x887601feu); return; }
                uint32_t surf = create_surface_obj(cpu, w, h, fourcc ? 0 : bpp, fourcc);
                if (!surf) { stdcall_ret(cpu,4,0x8007000eu); return; }
                if (caps & 0x200u) g_primary_surf = surf; /* DDSCAPS_PRIMARYSURFACE */
                if (pdesc && mem_r32(cpu, pdesc + 72) == 32 && (fourcc || mem_r32(cpu, pdesc + 84) != 0)) {
                    memcpy(cpu->mem + surf + 36, cpu->mem + pdesc + 72, 32);
                } else {
                    mem_w32(cpu, surf + 36 + 0, 32);
                    mem_w32(cpu, surf + 36 + 4, 0x40u);
                    mem_w32(cpu, surf + 36 + 12, bpp);
                    mem_w32(cpu, surf + 36 + 16, bpp == 32 ? 0xFF0000u : 0xF800u);
                    mem_w32(cpu, surf + 36 + 20, bpp == 32 ? 0xFF00u : 0x07E0u);
                    mem_w32(cpu, surf + 36 + 24, bpp == 32 ? 0xFFu : 0x001Fu);
                    mem_w32(cpu, surf + 36 + 28, 0u);
                }
                mem_w32(cpu, surf + SURFACE_CAPS, caps);
                if (caps & 0x400000u) {
                    uint32_t levels = 1;
                    for (uint32_t n = w > h ? w : h; n > 1; n /= 2) ++levels;
                    uint32_t requested = mem_r32(cpu, pdesc + 24);
                    if ((mem_r32(cpu, pdesc + 4) & 0x20000u) && requested && requested < levels)
                        levels = requested;
                    mem_w32(cpu, surf + MIP_LEVELS, levels);
                }
                if (ppsurf) mem_w32(cpu, ppsurf, surf);
                stdcall_ret(cpu, 4, 0);
                return;
            }
            case 8: {
                uint32_t ctx = arg32(cpu, 3), cb = arg32(cpu, 4);
                if (cb) {
                    static const uint32_t modes[][3] = {
                        {640, 480, 16}, {640, 480, 32},
                        {854, 480, 16}, {854, 480, 32},
                        {800, 600, 16}, {800, 600, 32},
                        {1024, 768, 16}, {1024, 768, 32},
                        {1280, 720, 16}, {1280, 720, 32},
                    };
                    uint32_t ddsd = recomp_heap_alloc(cpu, 124, 1);
                    for (size_t i = 0; i < sizeof(modes)/sizeof(modes[0]); ++i) {
                        describe_display_mode(cpu, ddsd, modes[i][0], modes[i][1], modes[i][2]);
                        push32(cpu, ctx); push32(cpu, ddsd);
                        push32(cpu, RECOMP_RETURN_SENTINEL);
                        recomp_call(cpu, cb);
                        if (cpu->eax == 0) break;
                    }
                }
                stdcall_ret(cpu, 5, 0);
                return;
            }
            case 11: {
                uint32_t hal = arg32(cpu, 1), hel = arg32(cpu, 2);
                if (hal) {
                    uint32_t sz = mem_r32(cpu, hal);
                    if (sz > 4 && sz <= 512) memset(cpu->mem + hal + 4, 0, sz - 4);
                    mem_w32(cpu, hal + 4, 0x85C07FC1u);
                    mem_w32(cpu, hal + 32, 64u << 20);
                    mem_w32(cpu, hal + 36, 64u << 20);
                }
                if (hel) {
                    uint32_t sz = mem_r32(cpu, hel);
                    if (sz > 4 && sz <= 512) memset(cpu->mem + hel + 4, 0, sz - 4);
                }
                stdcall_ret(cpu, 3, 0); return;
            }
            case 12: {
                uint32_t ddsd = arg32(cpu, 1);
                if (!ddsd || mem_r32(cpu, ddsd) != 124) { stdcall_ret(cpu, 2, 0x80070057u); return; }
                int w, h;
                hal_game_size(&w, &h);
                describe_display_mode(cpu, ddsd, w, h, display_bits);
                stdcall_ret(cpu, 2, 0); return;
            }
            case 19: stdcall_ret(cpu, 1, 0); return;
            case 20: stdcall_ret(cpu, 3, 0); return;
            case 21: {
                uint32_t w = arg32(cpu, 1), h = arg32(cpu, 2);
                uint32_t bits = arg32(cpu, 3);
                if (!w || !h || (bits != 16 && bits != 32)) { stdcall_ret(cpu, 6, 0x80070057u); return; }
                display_bits = bits;
                hal_set_render_size(w, h);
                stdcall_ret(cpu, 6, 0); return;
            }
            case 23: {
                uint32_t pt = arg32(cpu, 2), pf = arg32(cpu, 3);
                if (pt) mem_w32(cpu, pt, 64u << 20);
                if (pf) mem_w32(cpu, pf, 64u << 20);
                stdcall_ret(cpu, 4, 0); return;
            }
            case 27: {
                uint32_t pid = arg32(cpu, 1);
                if (pid) {
                    memset(cpu->mem + pid, 0, 1072);
                    strcpy((char *)(cpu->mem + pid), "ps4vulkan.dll");
                    strcpy((char *)(cpu->mem + pid + 512), "Atlantis OpenGL");
                }
                stdcall_ret(cpu, 3, 0); return;
            }
        }
    }

    /* ---- IDirect3D7 ---- */
    if (iface == IFACE_D3D7) {
        switch (slot) {
            case 3: {
                uint32_t cb = arg32(cpu, 1), ctx = arg32(cpu, 2);
                if (cb) {
                    uint32_t desc = recomp_heap_alloc(cpu, 32, 1);
                    uint32_t name = recomp_heap_alloc(cpu, 32, 1);
                    uint32_t devdesc = recomp_heap_alloc(cpu, 256, 1);
                    strcpy((char *)(cpu->mem + desc), "Direct3D HAL");
                    strcpy((char *)(cpu->mem + name), "HAL");
                    mem_w32(cpu, devdesc + 0,   0x001BFFFFu);
                    mem_w32(cpu, devdesc + 60 + 0, 56);
                    mem_w32(cpu, devdesc + 60 + 4, 0xFFFFFFFFu);
                    mem_w32(cpu, devdesc + 60 + 8, 0xFFFFFFFFu);
                    mem_w32(cpu, devdesc + 60 + 12, 0xFFu);
                    mem_w32(cpu, devdesc + 60 + 16, 0x1FFFu);
                    mem_w32(cpu, devdesc + 60 + 20, 0x1FFFu);
                    mem_w32(cpu, devdesc + 60 + 24, 0xFFu);
                    mem_w32(cpu, devdesc + 60 + 28, 0xFFFFFFFFu);
                    mem_w32(cpu, devdesc + 60 + 32, 0xFFFFFFFFu);
                    mem_w32(cpu, devdesc + 60 + 36, 0xFFFFFFFFu);
                    mem_w32(cpu, devdesc + 60 + 40, 0xFFFFFFFFu);
                    mem_w32(cpu, devdesc + 60 + 44, 0xFFFFFFFFu);
                    mem_w32(cpu, devdesc + 116, 0x0500u);
                    mem_w32(cpu, devdesc + 120, 0x0400u);
                    mem_w32(cpu, devdesc + 180, 1);
                    mem_w32(cpu, devdesc + 184, 1);
                    mem_w32(cpu, devdesc + 188, 1024);
                    mem_w32(cpu, devdesc + 192, 1024);
                    mem_w32(cpu, devdesc + 220, 8);
                    static const uint8_t hal_guid[16] = {
                        0xe0,0x3d,0xe6,0x84, 0xaa,0x46, 0xcf,0x11,
                        0x81,0x6f, 0x00,0x00,0xc0,0x20,0x15,0x6e
                    };
                    memcpy(cpu->mem + devdesc + 204, hal_guid, 16);
                    push32(cpu, ctx); push32(cpu, devdesc); push32(cpu, name); push32(cpu, desc);
                    push32(cpu, RECOMP_RETURN_SENTINEL);
                    recomp_call(cpu, cb);
                }
                stdcall_ret(cpu, 3, 0); return;
            }
            case 4: {
                uint32_t ppdev = arg32(cpu, 3);
                uint32_t dev = make_com_object(cpu, IFACE_D3DDEV7, 64);
                set_render_target(cpu, dev, arg32(cpu,2));
                if (ppdev) mem_w32(cpu, ppdev, dev);
                stdcall_ret(cpu, 4, 0); return;
            }
            case 5: {
                uint32_t desc=arg32(cpu,1), fvf=mem_r32(cpu,desc+8), count=mem_r32(cpu,desc+12);
                uint32_t stride=((fvf&14)==4 ? 16 : 12) + ((fvf&16)?12:0) + ((fvf&32)?4:0)
                    + ((fvf&64)?4:0) + ((fvf&128)?4:0) + ((fvf>>8)&15)*8;
                if ((uint64_t)stride*count > cpu->mem_size) { stdcall_ret(cpu,4,0x8007000e); return; }
                uint32_t bytes=stride*count, data=recomp_heap_alloc(cpu,bytes,1);
                if (!data) { stdcall_ret(cpu,4,0x8007000e); return; }
                uint32_t vb=make_com_object(cpu,IFACE_VERTEXBUFFER,32);
                memcpy(cpu->mem+vb+16,cpu->mem+desc,16);
                mem_w32(cpu,vb+32,data); mem_w32(cpu,vb+36,bytes); mem_w32(cpu,vb+40,stride);
                mem_w32(cpu,arg32(cpu,2),vb);
                stdcall_ret(cpu,4,0); return;
            }
            case 6: {
                uint32_t cb = arg32(cpu, 2), ctx = arg32(cpu, 3);
                if (cb) {
                    uint32_t pf = recomp_heap_alloc(cpu, 32, 1);
                    mem_w32(cpu, pf + 0, 32); mem_w32(cpu, pf + 4, 0x400u);
                    mem_w32(cpu, pf + 12, 16); mem_w32(cpu, pf + 20, 0xFFFFu);
                    push32(cpu, ctx); push32(cpu, pf);
                    push32(cpu, RECOMP_RETURN_SENTINEL);
                    recomp_call(cpu, cb);
                }
                stdcall_ret(cpu, 4, 0); return;
            }
        }
    }

    static uint32_t stage_state[8][32], render_state[256];
    /* ---- IDirect3DDevice7 ---- */
    if (iface == IFACE_D3DDEV7) {
        switch (slot) {
            case 3: {
                uint32_t d = arg32(cpu, 1);
                if (d) {
                    memset(cpu->mem + d, 0, 236);
                    mem_w32(cpu, d + 0, 0x001BFFFFu);
                    mem_w32(cpu, d + 60, 56);
                    mem_w32(cpu, d + 64, 0xFFFFFFFFu);
                    mem_w32(cpu, d + 68, 0xFFFFFFFFu);
                    mem_w32(cpu, d + 116, 0x0500u);
                    mem_w32(cpu, d + 120, 0x0400u);
                    mem_w32(cpu, d + 188, 1024);
                    mem_w32(cpu, d + 192, 1024);
                    mem_w32(cpu, d + 220, 8);
                }
                stdcall_ret(cpu, 2, 0); return;
            }
            case 4: {
                uint32_t cb = arg32(cpu, 1), ctx = arg32(cpu, 2);
                if (cb) {
                    static const uint32_t fmts[][7] = {
                        {0x40u, 16, 0xF800u, 0x07E0u, 0x001Fu, 0x0000u},
                        {0x41u, 16, 0x7C00u, 0x03E0u, 0x001Fu, 0x8000u},
                        {0x41u, 16, 0x0F00u, 0x00F0u, 0x000Fu, 0xF000u},
                        {4, 0, 0, 0, 0, 0, DXT1},
                        {4, 0, 0, 0, 0, 0, DXT3},
                        {4, 0, 0, 0, 0, 0, DXT5},
                    };
                    uint32_t pf = recomp_heap_alloc(cpu, 32, 1);
                    for (size_t i = 0; i < sizeof(fmts)/sizeof(fmts[0]); ++i) {
                        mem_w32(cpu, pf + 0, 32); mem_w32(cpu, pf + 4, fmts[i][0]);
                        mem_w32(cpu, pf + 8, fmts[i][6]);
                        mem_w32(cpu, pf + 12, fmts[i][1]); mem_w32(cpu, pf + 16, fmts[i][2]);
                        mem_w32(cpu, pf + 20, fmts[i][3]); mem_w32(cpu, pf + 24, fmts[i][4]);
                        mem_w32(cpu, pf + 28, fmts[i][5]);
                        push32(cpu, ctx); push32(cpu, pf);
                        push32(cpu, RECOMP_RETURN_SENTINEL);
                        recomp_call(cpu, cb);
                        if (cpu->eax == 0) break;
                    }
                }
                stdcall_ret(cpu, 3, 0); return;
            }
            case 5: stdcall_ret(cpu, 1, 0); return; /* BeginScene */
            case 6: stdcall_ret(cpu, 1, 0); return; /* EndScene */
            case 7: {
                uint32_t pp = arg32(cpu, 1);
                if (pp) mem_w32(cpu, pp, make_com_object(cpu, IFACE_D3D7, 64));
                stdcall_ret(cpu, 2, 0); return;
            }
            case 8: /* SetRenderTarget */
                set_render_target(cpu, self, arg32(cpu,1));
                stdcall_ret(cpu, 3, 0); return;
            case 9: { /* GetRenderTarget */
                uint32_t pp=arg32(cpu,1), target=mem_r32(cpu,self+16);
                if (!pp) { stdcall_ret(cpu,2,0x80070057u); return; }
                if (target) mem_w32(cpu,target+4,mem_r32(cpu,target+4)+1);
                mem_w32(cpu,pp,target);
                stdcall_ret(cpu, 2, 0); return;
            }
            case 10: { /* Clear(this, count, rects, flags, color, z, stencil) */
                uint32_t flags = arg32(cpu, 3), color = arg32(cpu, 4), zbits = arg32(cpu, 5);
                float zf;
                memcpy(&zf, &zbits, 4);
                hal_clear(flags, color, zf);
                stdcall_ret(cpu, 7, 0); return;
            }
            case 11: stdcall_ret(cpu, 3, 0); return;
            case 12: stdcall_ret(cpu, 3, 0); return;
            case 13: { /* SetViewport */
                uint32_t vp = arg32(cpu, 1);
                if (!vp) { stdcall_ret(cpu, 2, 0x80070057u); return; }
                uint32_t x = mem_r32(cpu, vp), y = mem_r32(cpu, vp + 4);
                uint32_t w = mem_r32(cpu, vp + 8), h = mem_r32(cpu, vp + 12);
                uint32_t target = mem_r32(cpu, self + 16);
                if (!target || !w || !h || (uint64_t)x + w > mem_r32(cpu, target + 16) ||
                    (uint64_t)y + h > mem_r32(cpu, target + 20)) {
                    stdcall_ret(cpu, 2, 0x80070057u); return;
                }
                memcpy(cpu->mem + self + 20, cpu->mem + vp, 24);
                hal_set_viewport(x, y, w, h);
                stdcall_ret(cpu, 2, 0); return;
            }
            case 14: stdcall_ret(cpu, 3, 0); return;
            case 15: {
                uint32_t vp = arg32(cpu, 1);
                if (!vp) { stdcall_ret(cpu, 2, 0x80070057u); return; }
                memcpy(cpu->mem + vp, cpu->mem + self + 20, 24);
                stdcall_ret(cpu, 2, 0); return;
            }
            case 16: stdcall_ret(cpu, 2, 0); return;
            case 18: stdcall_ret(cpu, 3, 0); return;
            case 20: { /* SetRenderState */
                if (arg32(cpu,1)<256) render_state[arg32(cpu,1)] = arg32(cpu,2);
                hal_set_render_state(arg32(cpu, 1), arg32(cpu, 2));
                stdcall_ret(cpu, 3, 0); return;
            }
            case 21: {
                uint32_t k=arg32(cpu,1);
                if (arg32(cpu,2)) mem_w32(cpu,arg32(cpu,2),k<256 ? render_state[k] : 0);
                stdcall_ret(cpu,3,0); return;
            }
            case 25: { /* DrawPrimitive(this, ptype, fvf, verts, count, flags) */
                static int s_dp = 0;
                if (s_dp < 3) {
                    s_dp++;
                    fprintf(stderr, "[d3d7] DrawPrimitive #%d ret=0x%08x fvf=0x%x vcnt=%u\n",
                            s_dp, mem_r32(cpu, cpu->esp), arg32(cpu, 2), arg32(cpu, 4));
                }
                dispatch_draw(cpu, arg32(cpu, 1), arg32(cpu, 2), arg32(cpu, 3), arg32(cpu, 4), 0, 0);
                stdcall_ret(cpu, 6, 0); return;
            }
            case 26: { /* DrawIndexedPrimitive(this, ptype, fvf, verts, vcnt, idx, icnt, flags) */
                dispatch_draw(cpu, arg32(cpu, 1), arg32(cpu, 2), arg32(cpu, 3), arg32(cpu, 4),
                              arg32(cpu, 5), arg32(cpu, 6));
                stdcall_ret(cpu, 8, 0); return;
            }
            case 31:
            case 32: {
                uint32_t vb=arg32(cpu,2), start=arg32(cpu,3), count=arg32(cpu,4);
                if ((uint64_t)start+count<=mem_r32(cpu,vb+28))
                    dispatch_draw(cpu,arg32(cpu,1),mem_r32(cpu,vb+24),mem_r32(cpu,vb+32)+start*mem_r32(cpu,vb+40),
                                  count,slot==32 ? arg32(cpu,5):0,slot==32 ? arg32(cpu,6):0);
                stdcall_ret(cpu,slot==32 ? 8:6,0); return;
            }
            case 35: { /* SetTexture(this, stage, texSurf) */
                uint32_t stage = arg32(cpu, 1), surf = arg32(cpu, 2);
                uint32_t tid = surf ? mem_r32(cpu, surf + 68) : 0u;
                hal_set_texture((int)stage, tid);
                stdcall_ret(cpu, 3, 0); return;
            }
            case 36: {
                uint32_t stage=arg32(cpu,1), state=arg32(cpu,2);
                if (stage>=8 || state>=32) { stdcall_ret(cpu,4,0x80070057); return; }
                mem_w32(cpu,arg32(cpu,3),stage_state[stage][state]);
                stdcall_ret(cpu,4,0); return;
            }
            case 37: { /* SetTextureStageState */
                if (arg32(cpu,1)<8 && arg32(cpu,2)<32)
                    stage_state[arg32(cpu,1)][arg32(cpu,2)]=arg32(cpu,3);
                hal_set_texture_stage_state((int)arg32(cpu, 1), arg32(cpu, 2), arg32(cpu, 3));
                stdcall_ret(cpu, 4, 0); return;
            }
            case 38: {
                uint32_t p = arg32(cpu, 1);
                if (p) mem_w32(cpu, p, 1);
                stdcall_ret(cpu, 2, 0); return;
            }
            case 43: { /* Load(this, dstTex, dstPt, srcTex, srcRc, flags) */
                uint32_t dst = arg32(cpu, 1), dpt = arg32(cpu, 2), src = arg32(cpu, 3), srcrc = arg32(cpu, 4);
                int dx = dpt ? (int)mem_r32(cpu, dpt + 0) : 0;
                int dy = dpt ? (int)mem_r32(cpu, dpt + 4) : 0;
                int sx = srcrc ? (int)mem_r32(cpu, srcrc + 0) : 0;
                int sy = srcrc ? (int)mem_r32(cpu, srcrc + 4) : 0;
                int sw = srcrc ? ((int)mem_r32(cpu, srcrc + 8) - sx) : 0;
                int sh = srcrc ? ((int)mem_r32(cpu, srcrc + 12) - sy) : 0;
                if (src && dst && mem_r32(cpu,src+72))
                    memcpy(cpu->mem+dst+72,cpu->mem+src+72,12);
                blit_surface_rect(cpu, dst, dx, dy, src, sx, sy, sw, sh, 0);
                stdcall_ret(cpu, 6, 0); return;
            }
            case 42: /* CreateStateBlock */
                stdcall_ret(cpu,3,0x80004001u); return;
        }
    }

    /* ---- IDirectDrawSurface7 ---- */
    if (iface == IFACE_DDSURF7) {
        switch (slot) {
            case 0: {
                uint32_t ppv = arg32(cpu, 2);
                mem_w32(cpu, self + 4, mem_r32(cpu, self + 4) + 1u);
                if (ppv) mem_w32(cpu, ppv, self);
                stdcall_ret(cpu, 3, 0); return;
            }
            case 3: stdcall_ret(cpu, 2, 0); return;
            case 5: { /* Blt(this, dstRc, src, srcRc, flags, fx) */
                uint32_t drc = arg32(cpu, 1), src = arg32(cpu, 2), srcrc = arg32(cpu, 3);
                uint32_t flags = arg32(cpu, 4), fx = arg32(cpu, 5);
                if (flags & 0x400u) { /* DDBLT_COLORFILL */
                    if (!fx || mem_r32(cpu, fx) < 84) { stdcall_ret(cpu,6,0x80070057u); return; }
                    fill_surface_rect(cpu, self, drc, mem_r32(cpu,fx+80));
                    if (self == g_primary_surf) {
                        draw_backbuffer(cpu,self);
                        if (hal_present()) { cpu->halted=1; cpu->exit_code=0; }
                    }
                    stdcall_ret(cpu,6,0); return;
                }
                int dx = drc ? (int)mem_r32(cpu, drc + 0) : 0;
                int dy = drc ? (int)mem_r32(cpu, drc + 4) : 0;
                int sx = srcrc ? (int)mem_r32(cpu, srcrc + 0) : 0;
                int sy = srcrc ? (int)mem_r32(cpu, srcrc + 4) : 0;
                int sw = srcrc ? ((int)mem_r32(cpu, srcrc + 8) - sx) : 0;
                int sh = srcrc ? ((int)mem_r32(cpu, srcrc + 12) - sy) : 0;
                int full_source=src && !sx && !sy && (!sw || sw==(int)mem_r32(cpu,src+16))
                    && (!sh || sh==(int)mem_r32(cpu,src+20));
                if (src && !(self==g_primary_surf && full_source))
                    blit_surface_rect(cpu, self, dx, dy, src, sx, sy, sw, sh, flags & 0x8000u);
                if (src && self==g_primary_surf) {
                    if (full_source) upload_surface_to_hal(cpu,src);
                    draw_backbuffer(cpu,full_source ? src:self);
                    if (hal_present()) { cpu->halted=1; cpu->exit_code=0; }
                }
                stdcall_ret(cpu, 6, 0); return;
            }
            case 7: { /* BltFast(this, x, y, src, srcRc, trans) */
                int dx = (int)arg32(cpu, 1), dy = (int)arg32(cpu, 2);
                uint32_t src = arg32(cpu, 3), srcrc = arg32(cpu, 4);
                int sx = srcrc ? (int)mem_r32(cpu, srcrc + 0) : 0;
                int sy = srcrc ? (int)mem_r32(cpu, srcrc + 4) : 0;
                int sw = srcrc ? ((int)mem_r32(cpu, srcrc + 8) - sx) : 0;
                int sh = srcrc ? ((int)mem_r32(cpu, srcrc + 12) - sy) : 0;
                int full_source=src && !sx && !sy && (!sw || sw==(int)mem_r32(cpu,src+16))
                    && (!sh || sh==(int)mem_r32(cpu,src+20));
                if (src && !(self==g_primary_surf && full_source))
                    blit_surface_rect(cpu, self, dx, dy, src, sx, sy, sw, sh, arg32(cpu,5)&1);
                if (src && self==g_primary_surf) {
                    if (full_source) upload_surface_to_hal(cpu,src);
                    draw_backbuffer(cpu,full_source ? src:self);
                    if (hal_present()) { cpu->halted=1; cpu->exit_code=0; }
                }
                stdcall_ret(cpu, 6, 0); return;
            }
            case 11: { /* Flip(this, target, flags) */
                uint32_t bbsurf = g_primary_backbuf ? g_primary_backbuf : self;
                draw_backbuffer(cpu,bbsurf);
                if (hal_present()) {
                    cpu->halted = 1;
                    cpu->exit_code = 0;
                }
                stdcall_ret(cpu, 3, 0); return;
            }
            case 12: {
                uint32_t pps = arg32(cpu, 2);
                uint32_t caps = mem_r32(cpu, arg32(cpu, 1));
                uint32_t parent_caps = mem_r32(cpu, self + SURFACE_CAPS);
                uint32_t child = 0;
                if ((parent_caps & 0x400000u) && (caps & (0x400000u | 0x1000u)) &&
                    mem_r32(cpu, self + MIP_LEVELS) > 1) {
                    child = mem_r32(cpu, self + NEXT_MIP);
                    if (!child) {
                        uint32_t w = mem_r32(cpu, self + 16), h = mem_r32(cpu, self + 20);
                        child = create_surface_obj(cpu, w > 1 ? w/2 : 1, h > 1 ? h/2 : 1,
                                                   mem_r32(cpu, self + 32), mem_r32(cpu, self + 44));
                        if (!child) { stdcall_ret(cpu,3,0x8007000eu); return; }
                        memcpy(cpu->mem + child + 36, cpu->mem + self + 36, 32);
                        mem_w32(cpu, child + SURFACE_CAPS, parent_caps);
                        mem_w32(cpu, child + MIP_LEVELS, mem_r32(cpu, self + MIP_LEVELS) - 1);
                        mem_w32(cpu, self + NEXT_MIP, child);
                    }
                } else if (self == g_primary_surf && (caps & 4u)) {
                    if (!g_primary_backbuf)
                        g_primary_backbuf = create_surface_obj(cpu, mem_r32(cpu, self + 16),
                                                              mem_r32(cpu, self + 20), 16, 0);
                    child = g_primary_backbuf;
                }
                if (pps) mem_w32(cpu, pps, child);
                if (!child) { stdcall_ret(cpu, 3, 0x887600ffu); return; }
                mem_w32(cpu, child + 4, mem_r32(cpu, child + 4) + 1);
                stdcall_ret(cpu, 3, 0); return;
            }
            case 21: {
                uint32_t pf = arg32(cpu, 1);
                if (pf) memcpy(cpu->mem + pf, cpu->mem + self + 36, 32);
                stdcall_ret(cpu, 2, 0); return;
            }
            case 24: stdcall_ret(cpu, 1, 0); return;
            case 22: /* GetSurfaceDesc */
            case 25: { /* Lock */
                int lock = slot == 25;
                uint32_t rect = lock ? arg32(cpu,1) : 0;
                uint32_t d = arg32(cpu,lock ? 2 : 1);
                if (d) {
                    uint32_t h = mem_r32(cpu,self+20), pitch = mem_r32(cpu,self+24);
                    uint32_t pixels = mem_r32(cpu,self+28);
                    unsigned block = dxt_block_size(mem_r32(cpu,self+44));
                    if (rect) {
                        uint32_t x = mem_r32(cpu,rect), y = mem_r32(cpu,rect+4);
                        if (block && ((x|y)&3 || x >= mem_r32(cpu,self+16) || y >= h)) {
                            stdcall_ret(cpu,5,0x80070057u); return;
                        }
                        pixels += block ? (y/4)*pitch + (x/4)*block
                                        : y*pitch + x*(mem_r32(cpu,self+32)/8);
                    }
                    mem_w32(cpu,d+4,block ? (0x81007u | (lock ? 0x800u : 0)) : 0x1800fu);
                    mem_w32(cpu,d+104,mem_r32(cpu,self+SURFACE_CAPS));
                    mem_w32(cpu,d+8,h);
                    mem_w32(cpu,d+12,mem_r32(cpu,self+16));
                    mem_w32(cpu,d+16,block ? pitch*((h+3)/4) : pitch);
                    mem_w32(cpu,d+36,pixels);
                    memcpy(cpu->mem+d+72,cpu->mem+self+36,32);
                }
                stdcall_ret(cpu,lock ? 5 : 2,0); return;
            }
            case 27: stdcall_ret(cpu, 1, 0); return;
            case 28: mem_w32(cpu,self+84,arg32(cpu,1)); stdcall_ret(cpu,2,0); return;
            case 29: { /* SetColorKey(this, flags, pKey) */
                uint32_t pkey = arg32(cpu, 2);
                if (pkey) {
                    mem_w32(cpu, self + 72, 1u);
                    mem_w32(cpu, self + 76, mem_r32(cpu, pkey + 0));
                    mem_w32(cpu, self + 80, mem_r32(cpu, pkey + 4));
                } else {
                    mem_w32(cpu, self + 72, 0u);
                }
                upload_surface_to_hal(cpu, self);
                stdcall_ret(cpu, 3, 0); return;
            }
            case 32: { /* Unlock(this, rc) */
                upload_surface_to_hal(cpu, self);
                stdcall_ret(cpu, 2, 0); return;
            }
            case 45: case 47:
                mem_w32(cpu,self+(slot==45?88:92),arg32(cpu,1)); stdcall_ret(cpu,2,0); return;
            case 46: case 48:
                mem_w32(cpu,arg32(cpu,1),mem_r32(cpu,self+(slot==46?88:92))); stdcall_ret(cpu,2,0); return;
            case 36: {
                uint32_t pp = arg32(cpu, 1);
                if (pp) mem_w32(cpu, pp, make_com_object(cpu, IFACE_DDRAW7, 64));
                stdcall_ret(cpu, 2, 0); return;
            }
        }
    }

    fprintf(stderr, "Unsupported graphics interface %u slot %u\n", iface, slot);
    cpu->halted=1;
}
