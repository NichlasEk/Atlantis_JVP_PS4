#include <SDL.h>
#include "recomp_hal.h"
#include <orbis/Pad.h>
#include <orbis/UserService.h>

/* These SDL2 port driver entry points update buffered events and polled state together. */
int SDL_SendKeyboardKey(Uint8 state, SDL_Scancode code);
int SDL_SendMouseMotion(SDL_Window *, Uint32 id, int relative, int x, int y);
int SDL_SendMouseButton(SDL_Window *, Uint32 id, Uint8 state, Uint8 button);
void SDL_SetKeyboardFocus(SDL_Window *);
void SDL_SetMouseFocus(SDL_Window *);
static int axis(int value) {
    value -= 128;
    if (abs(value) < 24) return 0;
    return value > 0 ? value-23 : value+23;
}
/* Suppress worn DualShock 4 potentiometer dropouts that jump from one
 * direction to the opposite (or briefly dip through center into the opposite
 * direction). Normal reversals that rest in the deadzone for >= 40 ms are
 * instant; direct jumps require 90 ms of sustained opposite input across
 * distinct pad reports. */
struct StickAxis {
    int accepted, pending;
    uint64_t timestamp;
    Uint32 pending_since;
    Uint32 zero_since;
};
static int filter_axis(struct StickAxis *state, int raw, uint64_t timestamp, Uint32 now, const char *name) {
    int value=axis(raw);
    if (value==0) {
        state->pending=0;
        state->pending_since=0;
        if (!state->zero_since) state->zero_since=now;
        if (now - state->zero_since >= 40) state->accepted=0;
        return 0;
    }
    state->zero_since=0;
    if (abs(state->accepted)>=15 && ((value>0) != (state->accepted>0))) {
        int sign=value>0 ? 1 : -1;
        if (state->pending!=sign) {
            static unsigned reports;
            if (reports++<20)
                fprintf(stderr,"[pad] filtered %s reversal %d to %d (raw %d)\n",name,state->accepted,value,raw);
            state->pending=sign;
            state->timestamp=timestamp;
            state->pending_since=now;
            return 0;
        }
        if (state->timestamp==timestamp || now - state->pending_since < 90)
            return 0;
    }
    state->pending=0;
    state->accepted=value;
    return value;
}
void ps4_pad_poll(SDL_Window *window) {
    static int handle=-1;
    static Uint32 last, previous;
    Uint32 now=SDL_GetTicks();
    if (now-last < 8) return;
    Uint32 dt=now-last;
    last=now;
    if (handle<0) {
        OrbisUserServiceUserId user;
        sceUserServiceInitialize(NULL);
        scePadInit();
        if (sceUserServiceGetInitialUser(&user)<0) return;
        handle=scePadOpen(user,0,0,NULL);
        if (handle<0) return;
        SDL_SetKeyboardFocus(window);
        SDL_SetMouseFocus(window);
    }
    OrbisPadData pad={0};
    int connected=scePadReadState(handle,&pad)>=0 && pad.connected;
    Uint32 keys=connected ? pad.buttons : 0;
    int menu=SDL_ShowCursor(SDL_QUERY)==SDL_ENABLE;
    Uint32 directions=ORBIS_PAD_BUTTON_LEFT|ORBIS_PAD_BUTTON_RIGHT|ORBIS_PAD_BUTTON_UP|ORBIS_PAD_BUTTON_DOWN;
    if (menu) keys &= ~directions;
    if (connected && !menu) {
        if (axis(pad.leftStick.x)<-15) keys|=ORBIS_PAD_BUTTON_LEFT;
        if (axis(pad.leftStick.x)>15) keys|=ORBIS_PAD_BUTTON_RIGHT;
        if (axis(pad.leftStick.y)<-15) keys|=ORBIS_PAD_BUTTON_UP;
        if (axis(pad.leftStick.y)>15) keys|=ORBIS_PAD_BUTTON_DOWN;
    }
    /* Remember what Cross did on press, even if the click closes a menu. */
    static int cross_is_click, previous_click;
    if ((keys & ORBIS_PAD_BUTTON_CROSS) && !(previous & ORBIS_PAD_BUTTON_CROSS))
        cross_is_click=SDL_ShowCursor(SDL_QUERY)==SDL_ENABLE;
    const struct { Uint32 mask; SDL_Scancode code; } map[]={
        {ORBIS_PAD_BUTTON_LEFT,SDL_SCANCODE_LEFT}, {ORBIS_PAD_BUTTON_RIGHT,SDL_SCANCODE_RIGHT},
        {ORBIS_PAD_BUTTON_UP,SDL_SCANCODE_UP}, {ORBIS_PAD_BUTTON_DOWN,SDL_SCANCODE_DOWN},
        {ORBIS_PAD_BUTTON_OPTIONS|ORBIS_PAD_BUTTON_CIRCLE,SDL_SCANCODE_ESCAPE},
        {ORBIS_PAD_BUTTON_SQUARE,SDL_SCANCODE_SPACE}, {ORBIS_PAD_BUTTON_TRIANGLE,SDL_SCANCODE_O},
        {ORBIS_PAD_BUTTON_L1,SDL_SCANCODE_RIGHTBRACKET}, {ORBIS_PAD_BUTTON_R1,SDL_SCANCODE_LEFTBRACKET},
        {ORBIS_PAD_BUTTON_L2,SDL_SCANCODE_Z}, {ORBIS_PAD_BUTTON_R3,SDL_SCANCODE_F},
        {ORBIS_PAD_BUTTON_L3|ORBIS_PAD_BUTTON_TOUCH_PAD,SDL_SCANCODE_J},
        {cross_is_click ? 0u:ORBIS_PAD_BUTTON_CROSS,SDL_SCANCODE_KP_0}
    };
    for (size_t i=0;i<sizeof(map)/sizeof(map[0]);++i) {
        int down=!!(keys&map[i].mask);
        if (down != !!(previous&map[i].mask)) SDL_SendKeyboardKey(down,map[i].code);
    }
    static struct StickAxis stick_rx, stick_ry, stick_lx, stick_ly;
    static float fraction_x, fraction_y;
    static int last_menu;
    if (!connected || last_menu!=menu) {
        stick_rx=(struct StickAxis){0};
        stick_ry=(struct StickAxis){0};
        stick_lx=(struct StickAxis){0};
        stick_ly=(struct StickAxis){0};
        fraction_x=fraction_y=0;
    }
    last_menu=menu;
    if (connected) {
        if (dt>100) dt=100;
        int vx=filter_axis(&stick_rx,pad.rightStick.x,pad.timestamp,now,menu ? "menu-rx" : "3d-rx");
        int vy=filter_axis(&stick_ry,pad.rightStick.y,pad.timestamp,now,menu ? "menu-ry" : "3d-ry");
        if (menu) {
            int lx=filter_axis(&stick_lx,pad.leftStick.x,pad.timestamp,now,"menu-lx");
            int ly=filter_axis(&stick_ly,pad.leftStick.y,pad.timestamp,now,"menu-ly");
            vx = abs(lx) > abs(vx) ? lx : vx;
            vy = abs(ly) > abs(vy) ? ly : vy;
            if (pad.buttons & (ORBIS_PAD_BUTTON_LEFT|ORBIS_PAD_BUTTON_RIGHT))
                vx=38*(!!(pad.buttons&ORBIS_PAD_BUTTON_RIGHT)-!!(pad.buttons&ORBIS_PAD_BUTTON_LEFT));
            if (pad.buttons & (ORBIS_PAD_BUTTON_UP|ORBIS_PAD_BUTTON_DOWN))
                vy=38*(!!(pad.buttons&ORBIS_PAD_BUTTON_DOWN)-!!(pad.buttons&ORBIS_PAD_BUTTON_UP));
        }
        fraction_x += vx*(int)dt*0.007f;
        fraction_y += vy*(int)dt*0.007f;
        int dx=fraction_x,dy=fraction_y;
        fraction_x-=dx; fraction_y-=dy;
        if (dx||dy) {
            if (SDL_ShowCursor(SDL_QUERY)==SDL_ENABLE) {
                int x,y,left=0,top=0,right,bottom;
                SDL_GetMouseState(&x,&y);
                hal_game_size(&right,&bottom);
                hal_pointer_coords(&left,&top,1);
                hal_pointer_coords(&right,&bottom,1);
                x=SDL_clamp(x+dx,left,right-1);
                y=SDL_clamp(y+dy,top,bottom-1);
                SDL_SendMouseMotion(window,0,0,x,y);
                static unsigned logged_directions;
                unsigned direction = dy < 0 ? 1u : dy > 0 ? 2u : 4u;
                if (!(logged_directions & direction)) {
                    fprintf(stderr,"[pad] stick %u,%u delta %d,%d pointer %d,%d\n",
                            (unsigned)pad.rightStick.x,(unsigned)pad.rightStick.y,dx,dy,x,y);
                    logged_directions |= direction;
                }
            } else {
                SDL_SendMouseMotion(window,0,1,dx,dy);
            }
        }
    }
    /* SDL attaches the current pointer position to the button event. */
    int click=!!(keys&ORBIS_PAD_BUTTON_R2) || (cross_is_click && (keys&ORBIS_PAD_BUTTON_CROSS));
    if (click!=previous_click) {
        SDL_SendMouseButton(window,0,click,SDL_BUTTON_LEFT);
        if (click) {
            int x,y;
            SDL_GetMouseState(&x,&y);
            fprintf(stderr,"[pad] click at %d,%d\n",x,y);
        }
        previous_click=click;
    }
    previous=keys;
}
