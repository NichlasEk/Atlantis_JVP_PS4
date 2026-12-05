#include "win32.h"
#include <SDL.h>
#include "recomp_hal.h"
SDL_Window *hal_window(void);
int gdi_call(RecompCpu *,const char *);

static SDL_Window *window;

static uint32_t wndproc;
static int cursor_count;
static const uint32_t hwnd = 0x10001, desktop = 0x10002;

typedef struct { uint32_t hwnd, id, wp, lp, time, x, y; } Message;
static Message messages[256];
static unsigned count;
static void post(uint32_t id,uint32_t wp,uint32_t lp) {
    if (count>=256) return;
    int x,y; SDL_GetMouseState(&x,&y);
    hal_pointer_coords(&x, &y, 0);
    messages[count++]=(Message){id==0x12 ? 0 : hwnd,id,wp,lp,guest_tick_count(),x,y};
}

/* LithTech shows the cursor in menus and hides it for mouse look. */
static void update_mouse_capture(int focused) {
#ifdef __ORBIS__
    /* Pad motion already provides relative deltas, including at the screen edges. */
    (void)focused;
#else
    SDL_bool capture = focused && cursor_count < 0 ? SDL_TRUE : SDL_FALSE;
    if (window && capture != SDL_GetRelativeMouseMode() && SDL_SetRelativeMouseMode(capture) < 0)
        fprintf(stderr, "[platform] relative mouse: %s\n", SDL_GetError());
#endif
}

void window_event(const SDL_Event *e) {
    if (e->type==SDL_QUIT) post(0x10,0,0);
    if (e->type==SDL_WINDOWEVENT) {
        switch (e->window.event) {
        case SDL_WINDOWEVENT_FOCUS_GAINED: update_mouse_capture(1); post(0x1c,1,0); post(7,0,0); break;
        case SDL_WINDOWEVENT_FOCUS_LOST: update_mouse_capture(0); post(8,0,0); post(0x1c,0,0); break;
        case SDL_WINDOWEVENT_CLOSE: post(0x10,0,0); break;
        }
    }
    if (e->type==SDL_MOUSEMOTION || e->type==SDL_MOUSEBUTTONDOWN || e->type==SDL_MOUSEBUTTONUP) {
        int motion=e->type==SDL_MOUSEMOTION;
        int x=motion ? e->motion.x:e->button.x, y=motion ? e->motion.y:e->button.y;
        hal_pointer_coords(&x, &y, 0);
        unsigned id=0x200;
        if (!motion) {
            unsigned b=e->button.button;
            id=b==SDL_BUTTON_LEFT ? 0x201 : b==SDL_BUTTON_RIGHT ? 0x204 : 0x207;
            if (e->type==SDL_MOUSEBUTTONUP) ++id;
        }
        post(id,SDL_GetMouseState(NULL,NULL)&3,((uint32_t)(uint16_t)y<<16)|(uint16_t)x);
    }
}

static int open_window(const char *title, int w, int h) {
#ifndef __ORBIS__
    SDL_SetHintWithPriority(SDL_HINT_VIDEODRIVER, "wayland", SDL_HINT_OVERRIDE);
    SDL_SetHintWithPriority(SDL_HINT_AUDIODRIVER, "pipewire", SDL_HINT_OVERRIDE);
#endif
    const char *limit = getenv("ATLANTIS_FRAMES");
    if (hal_init(w, h, title, 0, getenv("ATLANTIS_CAPTURE"), limit ? atoi(limit) : 0) != 0) goto fail;
    window = hal_window();
    fprintf(stderr, "[platform] window %dx%d via %s, audio output via %s\n",
            w, h, SDL_GetCurrentVideoDriver(), SDL_GetCurrentAudioDriver());
    atexit(hal_shutdown);
    return 1;
fail:
    fprintf(stderr, "[platform] %s\n", SDL_GetError());
    SDL_Quit();
    window = NULL;
    return 0;
}

#define API(s) (!strcmp(name, (s)))
#define ARG(i) guest_arg(cpu, (i))
#define RET(n, v) return guest_return(cpu, (n), (v))

int user_call(RecompCpu *cpu, const char *name) {
    if (API("PeekMessageA")) {
        hal_poll_input(NULL);
        uint32_t vk; int down;
        while (hal_pop_win32_key(&vk,&down,1)) post(down ? 0x100:0x101,vk,down ? 1:0xc0000001u);
        for (unsigned i=0;i<count;++i) {
            Message *m=&messages[i];
            if (ARG(1) && m->hwnd!=ARG(1) && m->id!=0x12) continue;
            if ((ARG(2) || ARG(3)) && (m->id<ARG(2) || m->id>ARG(3)) && m->id!=0x12) continue;
            memcpy(cpu->mem+ARG(0),m,sizeof(*m));
            if (ARG(4)&1) { --count; memmove(m,m+1,(count-i)*sizeof(*m)); }
            RET(5,1);
        }
        RET(5,0);
    }
    if (API("TranslateMessage")) RET(1,1);
    if (API("PostMessageA")) { post(ARG(1),ARG(2),ARG(3)); RET(4,1); }
    if (API("PostQuitMessage")) { post(0x12,ARG(0),0); RET(1,0); }
    if (API("CallWindowProcA") || API("DispatchMessageA")) {
        int direct=API("CallWindowProcA");
        uint32_t fn=direct ? ARG(0):wndproc;
        uint32_t msg[4];
        if (direct) for (int i=0;i<4;++i) msg[i]=ARG(i+1);
        else memcpy(msg,cpu->mem+ARG(0),sizeof(msg));
        if (fn) {
            for (int i=3;i>=0;--i) push32(cpu,msg[i]);
            push32(cpu,RECOMP_RETURN_SENTINEL);
            recomp_call(cpu,fn);
        }
        RET(direct ? 5:1,cpu->eax);
    }
    if (API("GetAsyncKeyState")) {
        int vk=ARG(0), down=0;
        if (vk==1 || vk==2) down=SDL_GetMouseState(NULL,NULL)&(vk==1?SDL_BUTTON_LMASK:SDL_BUTTON_RMASK);
        else {
            int k=SDL_GetScancodeFromKey(vk>='A'&&vk<='Z' ? vk+32 : vk==27 ? SDLK_ESCAPE : vk);
            down=k && SDL_GetKeyboardState(NULL)[k];
        }
        RET(1,down ? 0x8000:0);
    }
    if (API("GetClassLongA")) RET(2,0);
    if (API("BeginPaint")) { memset(cpu->mem+ARG(1),0,64); RET(2,0); }
    if (API("EndPaint")) RET(2,1);
    if (API("DestroyWindow")) { post(2,0,0); RET(1,1); }
    if (API("AdjustWindowRect")) RET(3,1);
    if (API("SetWindowPos")) {
#ifndef __ORBIS__
        int w = ARG(4), h = ARG(5);
        if (window && !(ARG(6)&1) && w>0 && w<=8192 && h>0 && h<=8192) SDL_SetWindowSize(window,w,h);
#endif
        if (window && (ARG(6)&0x40)) SDL_ShowWindow(window);
        RET(7,1);
    }
    if (API("GetWindowLongA") || API("SetWindowLongA")) {
        static uint32_t style, exstyle, userdata;
        uint32_t *field = (int)ARG(1)==-4 ? &wndproc : (int)ARG(1)==-16 ? &style :
                          (int)ARG(1)==-20 ? &exstyle : &userdata;
        uint32_t prior = *field;
        if (API("SetWindowLongA")) { *field=ARG(2); RET(3,prior); }
        RET(2,prior);
    }
    if (API("ClientToScreen") || API("ScreenToClient")) RET(2,1);
    if (API("GetDC")) return gdi_call(cpu,"CreateCompatibleDC");
    if (API("ReleaseDC")) RET(2,1);
    if (API("SetCursor")) { static uint32_t cursor; uint32_t old=cursor; cursor=ARG(0); RET(1,old); }
    if (API("SetCursorPos")) {
        int x = ARG(0), y = ARG(1);
        hal_pointer_coords(&x, &y, 1);
#ifdef __ORBIS__
        extern int SDL_SendMouseMotion(SDL_Window *, Uint32, int, int, int);
        if (window && cursor_count>=0) {
            int old_x, old_y;
            static unsigned jumps;
            SDL_GetMouseState(&old_x,&old_y);
            if ((abs(y-old_y)>32 || abs(x-old_x)>32) && jumps<12) {
                ++jumps;
                fprintf(stderr,"[cursor] game warp %d,%d to %d,%d\n",old_x,old_y,x,y);
            }
            SDL_SendMouseMotion(window,0,0,x,y);
        }
#else
        if (window && !SDL_GetRelativeMouseMode()) SDL_WarpMouseInWindow(window, x, y);
#endif
        RET(2,1);
    }
    if (API("ClipCursor")) { if (window) SDL_SetWindowGrab(window,!!ARG(0)); RET(1,1); }
    if (API("IsIconic")) RET(1, window && (SDL_GetWindowFlags(window)&SDL_WINDOW_MINIMIZED));
    if (API("SystemParametersInfoA")) RET(4, ARG(0) == 0x61);
    if (API("GetDesktopWindow")) RET(0, desktop);
    if (API("LoadIconA") || API("LoadCursorA")) RET(2, ARG(1));
    if (API("RegisterClassA")) {
        wndproc = mem_r32(cpu, ARG(0) + 4);
        RET(1, 1);
    }
    if (API("CreateWindowExA")) {
        const char *title = ARG(2) ? (char *)cpu->mem + ARG(2) : "Atlantis";
        int w = (int)ARG(6), h = (int)ARG(7);
        if (!open_window(title, w > 0 && w < 8192 ? w : 640, h > 0 && h < 8192 ? h : 480)) {
            cpu->halted = 1;
            RET(12, 0);
        }
        RET(12, hwnd);
    }
    if (API("ShowWindow")) {
        if (window) {
            if (ARG(1)) SDL_ShowWindow(window);
            else SDL_HideWindow(window);
        }
        RET(2, 1);
    }
    if (API("GetWindowRect") || API("GetClientRect")) {
        int w = 640, h = 480;
        if (window) hal_game_size(&w, &h);
        uint32_t p = ARG(1);
        mem_w32(cpu, p, 0); mem_w32(cpu, p + 4, 0);
        mem_w32(cpu, p + 8, w); mem_w32(cpu, p + 12, h);
        RET(2, 1);
    }
    if (API("ShowCursor")) {
        cursor_count += ARG(0) ? 1 : -1;
        if (window) {
            SDL_ShowCursor(cursor_count >= 0);
            update_mouse_capture(SDL_GetKeyboardFocus() == window);
        }
        RET(1, cursor_count);
    }
    if (API("SetFocus")) { if (window) SDL_RaiseWindow(window); RET(1, hwnd); }
    if (API("UpdateWindow")) RET(1, 1);
    if (API("DefWindowProcA")) RET(4, 0);
    if (API("MessageBoxA")) {
        fprintf(stderr, "[dialog] %s: %s\n", ARG(2) ? (char *)cpu->mem + ARG(2) : "Atlantis",
                ARG(1) ? (char *)cpu->mem + ARG(1) : "");
        RET(4, 1);
    }
    return 0;
}
