/* Pacbrew's SDL_ttf calls the function forms. The OpenOrbis SDL2 exports
 * the same operations through the SDL_RWops method table. */
#include <SDL_rwops.h>
#undef SDL_RWsize
#undef SDL_RWseek
#undef SDL_RWtell
#undef SDL_RWread
#undef SDL_RWclose
Sint64 SDL_RWsize(SDL_RWops *rw) { return rw->size(rw); }
Sint64 SDL_RWseek(SDL_RWops *rw, Sint64 offset, int whence) { return rw->seek(rw,offset,whence); }
Sint64 SDL_RWtell(SDL_RWops *rw) { return rw->seek(rw,0,RW_SEEK_CUR); }
size_t SDL_RWread(SDL_RWops *rw, void *p, size_t size, size_t n) { return rw->read(rw,p,size,n); }
int SDL_RWclose(SDL_RWops *rw) { return rw->close(rw); }
