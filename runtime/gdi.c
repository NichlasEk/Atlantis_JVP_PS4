#include "win32.h"

#include <limits.h>
#include <iconv.h>
#ifdef __ORBIS__
#include <SDL_ttf.h>
static char registered_fonts[16][PATH_MAX];
static unsigned font_count;
static TTF_Font *open_fonts[257]; /* Includes the default stock font. */
#else
#include <cairo/cairo.h>
#include <fontconfig/fontconfig.h>
#endif
int game_path(const char *, char [PATH_MAX]);

enum { DC_BASE = 0x51000000, FONT_BASE = 0x52000000, BITMAP_BASE = 0x53000000,
       STOCK_BASE = 0x50000000 };
typedef struct {
    int used;
    uint32_t pen, brush, font, bitmap, text, background, mode, spacing;
} DC;
static DC dcs[128];
static struct { int size; char face[80]; } fonts[256];
static struct { int w, h, stride, depth; uint32_t pixels; } bitmaps[256];
#define ARG(i) guest_arg(cpu, (i))
#define RET(n,v) return guest_return(cpu,(n),(v))
#define API(s) (!strcmp(name,(s)))

static void pixel(RecompCpu *cpu, unsigned bmp, int x, int y, uint32_t color) {
    if (bmp>=256 || !bitmaps[bmp].pixels || x<0 || y<0 || x>=bitmaps[bmp].w || y>=abs(bitmaps[bmp].h)) return;
    if (bitmaps[bmp].h>0) y=bitmaps[bmp].h-y-1;
    uint32_t p=bitmaps[bmp].pixels+y*bitmaps[bmp].stride;
    unsigned r=color&255, g=(color>>8)&255, b=(color>>16)&255;
    switch (bitmaps[bmp].depth) {
    case 1: {
        uint8_t mask=0x80>>(x&7), old=mem_r8(cpu,p+x/8);
        mem_w8(cpu,p+x/8,color ? old|mask : old&~mask); break;
    }
    case 8: mem_w8(cpu,p+x,(r+g+b)/3); break;
    case 16: mem_w16(cpu,p+x*2,((r>>3)<<10)|((g>>3)<<5)|(b>>3)); break;
    case 24: case 32:
        p+=x*(bitmaps[bmp].depth/8);
        mem_w8(cpu,p,b); mem_w8(cpu,p+1,g); mem_w8(cpu,p+2,r); break;
    }
}

static int text_call(RecompCpu *cpu, DC *dc, int draw) {
    unsigned src=guest_arg(cpu,draw?3:1), bytes=guest_arg(cpu,draw?4:2);
    if (bytes>65535 || src>cpu->mem_size || bytes>cpu->mem_size-src) return guest_return(cpu,draw?5:4,0);
    char *utf8=calloc((size_t)bytes*4+1,1);
    if (!utf8) return guest_return(cpu,draw?5:4,0);
    iconv_t conv=iconv_open("UTF-8","CP1252");
    size_t input=bytes, avail=(size_t)bytes*4;
    char *in=(char *)cpu->mem+src,*out=utf8;
    if (conv!=(iconv_t)-1) { iconv(conv,&in,&input,&out,&avail); iconv_close(conv); }
    unsigned fi=dc->font-FONT_BASE;
    const char *face=fi<256 && *fonts[fi].face ? fonts[fi].face : "Sans";
    int size=fi<256 ? fonts[fi].size:16;
#ifdef __ORBIS__
    if (!TTF_WasInit() && TTF_Init()) { free(utf8); RET(draw?5:4,0); }
    unsigned slot=fi<256 ? fi:256;
    TTF_Font *selected=open_fonts[slot];
    if (!selected) {
        for (unsigned i=0; i<font_count; ++i) {
            TTF_Font *candidate=TTF_OpenFont(registered_fonts[i],size);
            if (!candidate) continue;
            const char *family=TTF_FontFaceFamilyName(candidate);
            if (family && !strcasecmp(family,face)) { selected=candidate; break; }
            TTF_CloseFont(candidate);
        }
        if (!selected) selected=TTF_OpenFont("/app0/fonts/LiberationSans-Regular.ttf",size);
        open_fonts[slot]=selected;
    }
    if (!selected) { free(utf8); RET(draw?5:4,0); }
    int w=0, h=TTF_FontHeight(selected);
    if (bytes) TTF_SizeUTF8(selected,utf8,&w,&h);
    w += dc->spacing*(bytes?bytes-1:0);
    if (!draw) {
        uint32_t extent=guest_arg(cpu,3);
        mem_w32(cpu,extent,w); mem_w32(cpu,extent+4,h);
    } else if (bytes && w>0 && w<16384 && h>0 && h<512) {
        SDL_Surface *mask=TTF_RenderUTF8_Solid(selected,utf8,(SDL_Color){255,255,255,255});
        if (mask) {
            for (int y=0;y<h;++y) for (int x=0;x<w;++x) {
                int ink=x<mask->w && y<mask->h && ((uint8_t*)mask->pixels)[y*mask->pitch+x];
                if (ink || dc->mode==2) pixel(cpu,dc->bitmap-BITMAP_BASE,ARG(1)+x,ARG(2)+y,ink?dc->text:dc->background);
            }
            SDL_FreeSurface(mask);
        }
    }
    free(utf8);
#else
    cairo_surface_t *buf=cairo_image_surface_create(CAIRO_FORMAT_A8,1,1);
    cairo_t *cr=cairo_create(buf);
    cairo_select_font_face(cr,face,CAIRO_FONT_SLANT_NORMAL,CAIRO_FONT_WEIGHT_NORMAL);
    cairo_set_font_size(cr,size);
    cairo_text_extents_t ex; cairo_font_extents_t font;
    cairo_text_extents(cr,utf8,&ex); cairo_font_extents(cr,&font);
    int w=(int)ceil(ex.x_advance)+dc->spacing*(bytes?bytes-1:0), h=(int)ceil(font.height);
    if (!draw) {
        uint32_t extent=guest_arg(cpu,3);
        mem_w32(cpu,extent,w); mem_w32(cpu,extent+4,h);
    } else if (w>0 && w<16384 && h>0 && h<512) {
        cairo_scaled_font_t *scaled=cairo_scaled_font_reference(cairo_get_scaled_font(cr));
        cairo_destroy(cr); cairo_surface_destroy(buf);
        buf=cairo_image_surface_create(CAIRO_FORMAT_A8,w,h);
        cr=cairo_create(buf); cairo_set_scaled_font(cr,scaled); cairo_scaled_font_destroy(scaled);
        cairo_set_source_rgba(cr,1,1,1,1); cairo_move_to(cr,0,font.ascent); cairo_show_text(cr,utf8);
        cairo_surface_flush(buf);
        const uint8_t *mask=cairo_image_surface_get_data(buf); int stride=cairo_image_surface_get_stride(buf);
        int x0=guest_arg(cpu,1),y0=guest_arg(cpu,2);
        for (int y=0;y<h;++y) for (int x=0;x<w;++x) {
            uint8_t a=mask[y*stride+x];
            if (a>=128 || dc->mode==2) pixel(cpu,dc->bitmap-BITMAP_BASE,x0+x,y0+y,a>=128?dc->text:dc->background);
        }
    }
    free(utf8);
    cairo_destroy(cr); cairo_surface_destroy(buf);
#endif
    return guest_return(cpu,draw?5:4,1);
}

int gdi_call(RecompCpu *cpu, const char *name) {
    if (API("AddFontResourceA")) {
        char path[PATH_MAX];
#ifdef __ORBIS__
        int ok=game_path((char *)cpu->mem+ARG(0),path);
        if (ok) {
            unsigned i=0;
            while (i<font_count && strcmp(registered_fonts[i],path)) ++i;
            if (i==font_count && font_count<16) strcpy(registered_fonts[font_count++],path);
        }
#else
        int ok = game_path((char *)cpu->mem+ARG(0), path) &&
                 FcConfigAppFontAddFile(FcConfigGetCurrent(), (const FcChar8 *)path);
#endif
        RET(1,ok);
    }
    if (API("GetStockObject")) RET(1, STOCK_BASE + ARG(0));
    if (API("CreateCompatibleDC") || API("CreateDCA")) {
        for (size_t i = 0; i < 128; ++i) if (!dcs[i].used) {
            dcs[i] = (DC){ .used=1, .pen=STOCK_BASE+7, .brush=STOCK_BASE,
                .font=STOCK_BASE+13, .background=0xffffff, .mode=2 };
            RET(API("CreateDCA") ? 4 : 1, DC_BASE + i);
        }
        RET(API("CreateDCA") ? 4 : 1, 0);
    }
    if (API("CreateFontA")) {
        for (size_t i = 0; i < 256; ++i) if (!fonts[i].size) {
            fonts[i].size = ARG(0) ? abs((int32_t)ARG(0)) : 16;
            snprintf(fonts[i].face, sizeof(fonts[i].face), "%s", ARG(13) ? (char *)cpu->mem+ARG(13) : "");
            RET(14, FONT_BASE+i);
        }
        RET(14, 0);
    }
    if (API("CreateDIBSection")) {
        uint32_t info = ARG(1);
        int w = mem_r32(cpu,info+4), h = mem_r32(cpu,info+8), depth = mem_r16(cpu,info+14);
        if (w <= 0 || w > 16384 || !h || h < -16384 || h > 16384 || !depth || depth>32) RET(6,0);
        int stride = ((w*depth + 31)/32)*4;
        for (size_t i = 0; i < 256; ++i) if (!bitmaps[i].pixels) {
            uint32_t p = recomp_heap_alloc(cpu, (uint32_t)stride*abs(h), 1);
            if (!p) RET(6,0);
            bitmaps[i].w=w; bitmaps[i].h=h; bitmaps[i].depth=depth;
            bitmaps[i].stride=stride; bitmaps[i].pixels=p;
            mem_w32(cpu, ARG(3), p);
            RET(6, BITMAP_BASE+i);
        }
        RET(6, 0);
    }
    if (API("DeleteObject")) {
        uint32_t obj = ARG(0);
        if (obj-FONT_BASE < 256) {
#ifdef __ORBIS__
            unsigned slot=obj-FONT_BASE;
            if (open_fonts[slot]) TTF_CloseFont(open_fonts[slot]);
            open_fonts[slot]=NULL;
#endif
            fonts[obj-FONT_BASE].size = 0;
        }
        else if (obj-BITMAP_BASE < 256) {
            recomp_heap_free(cpu, bitmaps[obj-BITMAP_BASE].pixels);
            bitmaps[obj-BITMAP_BASE].pixels = 0;
        }
        RET(1,1);
    }
    uint32_t idx = ARG(0)-DC_BASE;
    if (idx >= 128 || !dcs[idx].used) return 0;
    DC *dc = &dcs[idx];
    if (API("GetTextExtentPoint32A") || API("TextOutA")) return text_call(cpu,dc,API("TextOutA"));
    if (API("Rectangle")) {
        int l=ARG(1),t=ARG(2),r=ARG(3),b=ARG(4);
        for (int y=t;y<b;++y) for (int x=l;x<r;++x) {
            uint32_t obj=(x==l || x==r-1 || y==t || y==b-1) ? dc->pen:dc->brush;
            if (obj!=STOCK_BASE+5 && obj!=STOCK_BASE+8)
                pixel(cpu,dc->bitmap-BITMAP_BASE,x,y,(obj==STOCK_BASE || obj==STOCK_BASE+6)?0xffffff:0);
        }
        RET(5,1);
    }
    if (API("SelectObject")) {
        uint32_t obj = ARG(1), *slot = &dc->font;
        if (obj-STOCK_BASE <= 5) slot=&dc->brush;
        else if (obj-STOCK_BASE <= 8) slot=&dc->pen;
        else if (obj-BITMAP_BASE < 256) slot=&dc->bitmap;
        uint32_t old = *slot;
        *slot = obj;
        RET(2,old);
    }
    if (API("DeleteDC")) { dc->used=0; RET(1,1); }
    if (API("GetTextCharacterExtra")) RET(1,dc->spacing);
    uint32_t *field = API("SetTextColor") ? &dc->text : API("SetBkMode") ? &dc->mode :
                      API("SetBkColor") ? &dc->background : API("SetTextCharacterExtra") ? &dc->spacing : NULL;
    if (field) { uint32_t prior = *field; *field = ARG(1); RET(2,prior); }
    return 0;
}
