#include "win32.h"
#include <SDL.h>
#include "recomp_hal.h"

#define INPUT_TRAPS 0xf2000000u
#define ARG(i) guest_arg(cpu, (i))
#define RET(n,v) return guest_return(cpu,(n),(v))
enum { INPUT, KEYBOARD, MOUSE };
static uint32_t tables[3], descriptor;

static uint8_t sdl_to_dik(SDL_Scancode sc) {
    switch (sc) {
        case SDL_SCANCODE_ESCAPE: return 0x01;
        case SDL_SCANCODE_1: return 0x02; case SDL_SCANCODE_2: return 0x03;
        case SDL_SCANCODE_3: return 0x04; case SDL_SCANCODE_4: return 0x05;
        case SDL_SCANCODE_5: return 0x06; case SDL_SCANCODE_6: return 0x07;
        case SDL_SCANCODE_7: return 0x08; case SDL_SCANCODE_8: return 0x09;
        case SDL_SCANCODE_9: return 0x0A; case SDL_SCANCODE_0: return 0x0B;
        case SDL_SCANCODE_BACKSPACE: return 0x0E;
        case SDL_SCANCODE_TAB: return 0x0F;
        case SDL_SCANCODE_Q: return 0x10; case SDL_SCANCODE_W: return 0x11;
        case SDL_SCANCODE_E: return 0x12; case SDL_SCANCODE_R: return 0x13;
        case SDL_SCANCODE_T: return 0x14; case SDL_SCANCODE_Y: return 0x15;
        case SDL_SCANCODE_U: return 0x16; case SDL_SCANCODE_I: return 0x17;
        case SDL_SCANCODE_O: return 0x18; case SDL_SCANCODE_P: return 0x19;
        case SDL_SCANCODE_RETURN: return 0x1C;
        case SDL_SCANCODE_LCTRL: return 0x1D;
        case SDL_SCANCODE_A: return 0x1E; case SDL_SCANCODE_S: return 0x1F;
        case SDL_SCANCODE_D: return 0x20; case SDL_SCANCODE_F: return 0x21;
        case SDL_SCANCODE_G: return 0x22; case SDL_SCANCODE_H: return 0x23;
        case SDL_SCANCODE_J: return 0x24; case SDL_SCANCODE_K: return 0x25;
        case SDL_SCANCODE_L: return 0x26;
        case SDL_SCANCODE_LSHIFT: return 0x2A;
        case SDL_SCANCODE_Z: return 0x2C; case SDL_SCANCODE_X: return 0x2D;
        case SDL_SCANCODE_C: return 0x2E; case SDL_SCANCODE_V: return 0x2F;
        case SDL_SCANCODE_B: return 0x30; case SDL_SCANCODE_N: return 0x31;
        case SDL_SCANCODE_M: return 0x32;
        case SDL_SCANCODE_RSHIFT: return 0x36;
        case SDL_SCANCODE_LALT: return 0x38;
        case SDL_SCANCODE_SPACE: return 0x39;
        case SDL_SCANCODE_F1: return 0x3B; case SDL_SCANCODE_F2: return 0x3C;
        case SDL_SCANCODE_F3: return 0x3D; case SDL_SCANCODE_F4: return 0x3E;
        case SDL_SCANCODE_F5: return 0x3F; case SDL_SCANCODE_F6: return 0x40;
        case SDL_SCANCODE_F7: return 0x41; case SDL_SCANCODE_F8: return 0x42;
        case SDL_SCANCODE_F9: return 0x43; case SDL_SCANCODE_F10: return 0x44;
        case SDL_SCANCODE_F11: return 0x57; case SDL_SCANCODE_F12: return 0x58;
        case SDL_SCANCODE_MINUS: return 0x0C; case SDL_SCANCODE_EQUALS: return 0x0D;
        case SDL_SCANCODE_LEFTBRACKET: return 0x1A; case SDL_SCANCODE_RIGHTBRACKET: return 0x1B;
        case SDL_SCANCODE_SEMICOLON: return 0x27; case SDL_SCANCODE_APOSTROPHE: return 0x28;
        case SDL_SCANCODE_GRAVE: return 0x29; case SDL_SCANCODE_BACKSLASH: return 0x2B;
        case SDL_SCANCODE_COMMA: return 0x33; case SDL_SCANCODE_PERIOD: return 0x34;
        case SDL_SCANCODE_SLASH: return 0x35;
        case SDL_SCANCODE_RCTRL: return 0x9D; case SDL_SCANCODE_RALT: return 0xB8;
        case SDL_SCANCODE_KP_ENTER: return 0x9C;
        case SDL_SCANCODE_KP_0: return 0x52; case SDL_SCANCODE_KP_1: return 0x4F;
        case SDL_SCANCODE_KP_2: return 0x50; case SDL_SCANCODE_KP_3: return 0x51;
        case SDL_SCANCODE_KP_4: return 0x4B; case SDL_SCANCODE_KP_5: return 0x4C;
        case SDL_SCANCODE_KP_6: return 0x4D; case SDL_SCANCODE_KP_7: return 0x47;
        case SDL_SCANCODE_KP_8: return 0x48; case SDL_SCANCODE_KP_9: return 0x49;
        case SDL_SCANCODE_HOME: return 0xC7; case SDL_SCANCODE_UP: return 0xC8;
        case SDL_SCANCODE_PAGEUP: return 0xC9; case SDL_SCANCODE_LEFT: return 0xCB;
        case SDL_SCANCODE_RIGHT: return 0xCD; case SDL_SCANCODE_END: return 0xCF;
        case SDL_SCANCODE_DOWN: return 0xD0; case SDL_SCANCODE_PAGEDOWN: return 0xD1;
        case SDL_SCANCODE_INSERT: return 0xD2; case SDL_SCANCODE_DELETE: return 0xD3;
        case SDL_SCANCODE_PAUSE: return 0xC5;
        case SDL_SCANCODE_KP_MULTIPLY: return 0x37;
        case SDL_SCANCODE_KP_MINUS: return 0x4A;
        case SDL_SCANCODE_KP_PLUS: return 0x4E;
        default: return 0;
    }
}

typedef struct { uint32_t type, instance, data, time, sequence; } InputEvent;
static InputEvent queue[3][512];
static unsigned head[3], tail[3], seq;
static uint32_t wheel_delta;

static void record(unsigned kind, uint32_t type, uint32_t instance, uint32_t data) {
    unsigned next=(tail[kind]+1)%512;
    if (next==head[kind]) head[kind]=(head[kind]+1)%512;
    /* LithTech measures time since its previous device poll using GetTickCount. */
    queue[kind][tail[kind]]=(InputEvent){type,instance,data,guest_tick_count(),++seq};
    tail[kind]=next;
}

void input_event(const SDL_Event *event) {
    if (event->type==SDL_KEYDOWN || event->type==SDL_KEYUP) {
        uint32_t dik=sdl_to_dik(event->key.keysym.scancode);
        if (dik && !event->key.repeat) record(KEYBOARD,4,dik,event->type==SDL_KEYDOWN ? 128:0);
    } else if (event->type==SDL_MOUSEBUTTONDOWN || event->type==SDL_MOUSEBUTTONUP) {
        unsigned b=event->button.button;
        unsigned instance=b==SDL_BUTTON_RIGHT ? 1 : b==SDL_BUTTON_MIDDLE ? 2 : b-1;
        record(MOUSE,4,instance,event->type==SDL_MOUSEBUTTONDOWN ? 128:0);
    } else if (event->type==SDL_MOUSEMOTION) {
        if (event->motion.xrel) record(MOUSE,1,0,event->motion.xrel);
        if (event->motion.yrel) record(MOUSE,1,1,event->motion.yrel);
    } else if (event->type==SDL_MOUSEWHEEL) {
        uint32_t delta=(uint32_t)event->wheel.y*120u;
        if (event->wheel.direction==SDL_MOUSEWHEEL_FLIPPED) delta=0u-delta;
        wheel_delta+=delta;
        record(MOUSE,1,2,delta);
    }
}

typedef struct { uint32_t type, instance, offset; } Mapping;
static Mapping mappings[3][256];
static unsigned mapping_count[3];

static int data_offset(unsigned kind, uint32_t type, uint32_t instance, uint32_t *offset) {
    for (unsigned i=0;i<mapping_count[kind];++i) {
        Mapping *m=&mappings[kind][i];
        if ((m->type & type) && m->instance==instance) {
            *offset=m->offset;
            return 1;
        }
    }
    return 0;
}

static void device_state(RecompCpu *cpu, unsigned kind, uint32_t out, uint32_t len) {
    hal_poll_input(NULL);
    memset(cpu->mem+out,0,len);
    if (kind==KEYBOARD) {
        int count;
        const uint8_t *keys=SDL_GetKeyboardState(&count);
        for (int i=0; i<count; ++i) {
            if (!keys[i]) continue;
            uint32_t dik=sdl_to_dik(i), offset=dik;
            if (!dik || (mapping_count[kind] && !data_offset(kind,4,dik,&offset))) continue;
            if (offset<len) mem_w8(cpu,out+offset,0x80);
        }
        return;
    }
    int x,y;
    uint32_t buttons=SDL_GetRelativeMouseState(&x,&y);
    const uint32_t axes[]={x,y,wheel_delta};
    wheel_delta=0;
    for (unsigned i=0; i<3; ++i) {
        uint32_t offset=i*4;
        if (mapping_count[kind] && !data_offset(kind,1,i,&offset)) continue;
        if (offset<=len && len-offset>=4) mem_w32(cpu,out+offset,axes[i]);
    }
    const uint32_t masks[]={SDL_BUTTON_LMASK,SDL_BUTTON_RMASK,SDL_BUTTON_MMASK,SDL_BUTTON_X1MASK};
    for (unsigned i=0; i<sizeof(masks)/sizeof(*masks); ++i) {
        if (!(buttons & masks[i])) continue;
        uint32_t offset=12+i;
        if (mapping_count[kind] && !data_offset(kind,4,i,&offset)) continue;
        if (offset<len) mem_w8(cpu,out+offset,0x80);
    }
}

static void guid(RecompCpu *cpu, uint32_t out, uint32_t kind, uint16_t group) {
    mem_w32(cpu,out,kind); mem_w16(cpu,out+4,group); mem_w16(cpu,out+6,0x11cf);
    const uint8_t tail[8] = {0xbf,0xc7,0x44,0x45,0x53,0x54,0,0};
    memcpy(cpu->mem+out+8, tail, 8);
}

static uint32_t object(RecompCpu *cpu, unsigned kind) {
    if (!tables[kind]) {
        tables[kind] = recomp_heap_alloc(cpu, 32*4, 1);
        for (unsigned s=0; s<32; ++s) mem_w32(cpu,tables[kind]+4*s,INPUT_TRAPS+kind*128+s*4);
    }
    uint32_t p = recomp_heap_alloc(cpu, 16, 1);
    mem_w32(cpu,p,tables[kind]); mem_w32(cpu,p+4,1);
    return p;
}

int create_input(RecompCpu *cpu) {
    mem_w32(cpu,ARG(2),object(cpu, INPUT));
    if (!descriptor) descriptor = recomp_heap_alloc(cpu, 640, 1);
    RET(4,0);
}

static void device_info(RecompCpu *cpu, int kind) {
    memset(cpu->mem+descriptor,0,580);
    mem_w32(cpu,descriptor,580);
    uint32_t id = kind==MOUSE ? 0x6f1d2b60 : 0x6f1d2b61;
    guid(cpu,descriptor+4,id,0xd5a0); guid(cpu,descriptor+20,id,0xd5a0);
    mem_w32(cpu,descriptor+36,kind==MOUSE ? 0x202 : 0x403);
    const char *name = kind==MOUSE ? "Mouse" : "Keyboard";
    strcpy((char *)cpu->mem+descriptor+40,name);
    strcpy((char *)cpu->mem+descriptor+300,name);
}

static int callback(RecompCpu *cpu, uint32_t fn, uint32_t ctx) {
    push32(cpu,ctx); push32(cpu,descriptor); push32(cpu,RECOMP_RETURN_SENTINEL);
    recomp_call(cpu,fn);
    return !cpu->halted && cpu->eax;
}

/* LithTech binds the names reported by DirectInput to the names in autoexec.cfg. */
static const char *key_name(SDL_Scancode sc) {
    switch (sc) {
    case SDL_SCANCODE_UP: return "Up Arrow";
    case SDL_SCANCODE_DOWN: return "Down Arrow";
    case SDL_SCANCODE_LEFT: return "Left Arrow";
    case SDL_SCANCODE_RIGHT: return "Right Arrow";
    case SDL_SCANCODE_PAGEUP: return "PgUp";
    case SDL_SCANCODE_PAGEDOWN: return "PgDn";
    case SDL_SCANCODE_KP_0: return "Numpad 0";
    default: return SDL_GetScancodeName(sc);
    }
}

static void enum_objects(RecompCpu *cpu, int kind, uint32_t cb, uint32_t ctx, uint32_t flags) {
    int count = kind==MOUSE ? 7 : SDL_NUM_SCANCODES;
    for (int i=0; i<count; ++i) {
        uint32_t idx = kind==MOUSE ? (unsigned)i : sdl_to_dik(i);
        if (kind==KEYBOARD && !idx) continue;
        int button = kind==KEYBOARD || i>=3;
        uint32_t type = button ? 4 : 1;
        if ((flags & 255) && !(flags & type)) continue;
        memset(cpu->mem+descriptor,0,316);
        mem_w32(cpu,descriptor,316);
        guid(cpu,descriptor+4,kind==KEYBOARD ? 0x55728220 : button ? 0xa36d02f0 : 0xa36d02e0+i,
             kind==KEYBOARD ? 0xd33c : 0xc9f3);
        uint32_t ofs = kind==KEYBOARD ? idx : button ? 12+i-3 : i*4;
        mem_w32(cpu,descriptor+20,ofs);
        mem_w32(cpu,descriptor+24,type | ((kind==MOUSE && button ? idx-3 : idx)<<8));
        char *name = (char *)cpu->mem+descriptor+32;
        if (kind==KEYBOARD) snprintf(name,260,"%s",key_name(i));
        else if (button) snprintf(name,260,"Button %d",i-3);
        else snprintf(name,260,"%c-axis","XYZ"[i]);
        if (!callback(cpu,cb,ctx)) break;
    }
}

int input_dispatch(RecompCpu *cpu, uint32_t addr) {
    uint32_t n=addr-INPUT_TRAPS;
    if (n>=3*128 || (n&3)) return 0;
    uint32_t kind=n/128, slot=(n%128)/4, self=ARG(0);
    if (slot==0) { mem_w32(cpu,ARG(2),self); mem_w32(cpu,self+4,mem_r32(cpu,self+4)+1); RET(3,0); }
    if (slot==1 || slot==2) {
        uint32_t refs=mem_r32(cpu,self+4)+(slot==1 ? 1 : -1);
        mem_w32(cpu,self+4,refs);
        if (!refs) recomp_heap_free(cpu,self);
        RET(1,refs);
    }
    if (kind==INPUT && slot==4) {
        uint32_t type=ARG(1), cb=ARG(2), ctx=ARG(3);
        for (int k=KEYBOARD; k<=MOUSE; ++k) {
            if (type && type!=(k==KEYBOARD ? 3 : 2)) continue;
            device_info(cpu,k);
            if (!callback(cpu,cb,ctx)) break;
        }
        RET(5,0);
    }
    if (kind==INPUT && (slot==3 || slot==9)) {
        uint32_t id=mem_r32(cpu,ARG(1));
        if (id!=0x6f1d2b60 && id!=0x6f1d2b61) RET(slot==3 ? 4 : 5,0x80070002);
        mem_w32(cpu,ARG(slot==3 ? 2 : 3),object(cpu,id==0x6f1d2b60 ? MOUSE : KEYBOARD));
        RET(slot==3 ? 4 : 5,0);
    }
    if (kind!=INPUT) {
        if (slot==4) { enum_objects(cpu,kind,ARG(1),ARG(2),ARG(3)); RET(4,0); }
        if (slot==5 || slot==6) {
            uint32_t prop=ARG(1), data=ARG(2);
            if (prop==1) {
                if (slot==6) mem_w32(cpu,self+12,mem_r32(cpu,data+16));
                else mem_w32(cpu,data+16,mem_r32(cpu,self+12));
            } else if (prop==4 && slot==5) {
                mem_w32(cpu,data+16,0x80000000u); mem_w32(cpu,data+20,0x7fffffffu);
            } else if (slot==5) RET(3,0x80004001u);
            RET(3,0);
        }
        if (slot==13) RET(3,0);
        if (slot==7 || slot==8 || slot==25) RET(1,0);
        if (slot==11) {
            uint32_t fmt=ARG(1), n=mem_r32(cpu,fmt+16), objects=mem_r32(cpu,fmt+20), step=mem_r32(cpu,fmt+4);
            if (n>256 || step<16) RET(2,0x80070057u);
            for (unsigned i=0;i<n;++i) {
                uint32_t obj=objects+i*step, type=mem_r32(cpu,obj+8);
                mappings[kind][i]=(Mapping){type&255,(type>>8)&65535,mem_r32(cpu,obj+4)};
            }
            mapping_count[kind]=n;
            RET(2,0);
        }
        if (slot==10) {
            hal_poll_input(NULL);
            uint32_t step=ARG(1), data=ARG(2), n=ARG(3), want=mem_r32(cpu,n), got=0;
            if (step<16) RET(5,0x80070057u);
            unsigned pos=head[kind];
            while (pos!=tail[kind] && got<want) {
                InputEvent *ev=&queue[kind][pos];
                pos=(pos+1)%512;
                uint32_t offset;
                if (!data_offset(kind,ev->type,ev->instance,&offset)) continue;
                if (data) {
                    mem_w32(cpu,data+step*got,offset);
                    mem_w32(cpu,data+step*got+4,ev->data);
                    mem_w32(cpu,data+step*got+8,ev->time);
                    mem_w32(cpu,data+step*got+12,ev->sequence);
                }
                ++got;
            }
            if (!(ARG(4)&1)) head[kind]=pos;
            mem_w32(cpu,n,got);
            RET(5,0);
        }
        if (slot==9) {
            device_state(cpu,kind,ARG(2),ARG(1));
            RET(3,0);
        }
    }
    fprintf(stderr,"Unimplemented DirectInput interface %u slot %u\n",kind,slot);
    cpu->halted=1;
    return 1;
}
