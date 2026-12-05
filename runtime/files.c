#define _GNU_SOURCE
#include "win32.h"
#include <dirent.h>
#include <fcntl.h>
#include <errno.h>
#include <fnmatch.h>
#include <limits.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

#define API(s) (!strcmp(name, (s)))
#define ARG(i) guest_arg(cpu, (i))
#define RET(n, v) return guest_return(cpu, (n), (v))
#define STR(i) ((char *)cpu->mem + ARG(i))

static FILE *files[512];
static char current_dir[PATH_MAX] = "C:\\Atlantis";
static struct Search {
    DIR *dir;
    char pattern[256], directory[PATH_MAX];
} searches[128];

#ifdef __ORBIS__
#include "assets.h"
/* Disc assets are read-only. Cache the spelling found on disc, including directory
 * components shared by different sounds and textures. A collision simply
 * takes the normal lookup path. Saves stay on the writable file path. */
typedef struct {
    char directory[PATH_MAX], component[256];
} DiscEntry;

static DiscEntry *disc_entry(const char *directory, const char *component) {
    static DiscEntry entries[512];
    uint32_t hash = 5381;
    for (const char *p = directory; *p; ++p) hash = hash * 33u + (unsigned char)*p;
    for (const char *p = component; *p; ++p) {
        unsigned char c = (unsigned char)*p;
        if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
        hash = hash * 33u + c;
    }
    return &entries[hash % 512];
}
#endif

static int find_component(const char *directory, char component[256], int disc) {
#ifdef __ORBIS__
    DiscEntry *entry = disc ? disc_entry(directory, component) : NULL;
    if (entry && !strcmp(entry->directory, directory) && !strcasecmp(entry->component, component)) {
        strcpy(component, entry->component);
        return 1;
    }
#else
    (void)disc;
#endif
    DIR *dir = opendir(directory);
    if (!dir) return -1;
    struct dirent *item;
    int found = 0;
    while ((item = readdir(dir))) {
        if (strcasecmp(component, item->d_name)) continue;
#ifdef __ORBIS__
        if (item->d_type == DT_LNK) { found = -1; break; }
        if (entry) {
            strcpy(entry->directory, directory);
            strcpy(entry->component, item->d_name);
        }
#endif
        strcpy(component, item->d_name);
        found = 1;
        break;
    }
    closedir(dir);
    return found;
}

int resolve_game_path(const char *win, char out[PATH_MAX], int create) {
    char full[PATH_MAX];
    if (!win[0]) return 0;
    if (win[1] != ':' && win[0] != '/' && win[0] != '\\') {
        int n = snprintf(full,sizeof(full),"%s/%s",current_dir,win);
        if (n<0 || (size_t)n>=sizeof(full)) return 0;
        win=full;
    }
    if (!strncasecmp(win, "C:", 2) || !strncasecmp(win,"D:",2)) win += 2;
    while (*win == '\\' || *win == '/') ++win;
    if (!strncasecmp(win, "Atlantis", 8) &&
        (win[8] == '/' || win[8] == '\\' || !win[8])) win += 8;
    char copy[PATH_MAX];
    if (strlen(win) >= sizeof(copy)) return 0;
    strcpy(copy, win);
    const char *root = GAME_ROOT;
    int disc = 0;
#ifdef __ORBIS__
    const char *first=win;
    while (*first) {
        first += strspn(first,"/\\");
        if (*first!='.' || (first[1]!='/' && first[1]!='\\')) break;
        ++first;
    }
    size_t n=strcspn(first,"/\\");
    if (n==6 && (!strncasecmp(first,"myproj",n) || !strncasecmp(first,"Movies",n))) {
        if (create) return 0;
        root=ps4_assets->game;
        disc=1;
    }
#endif
    strcpy(out, root);
    char *save = NULL;
    for (char *part = strtok_r(copy, "/\\", &save); part; part = strtok_r(NULL, "/\\", &save)) {
        if (!strcmp(part, ".")) continue;
        if (!strcmp(part, "..")) {
            if (strlen(out) <= strlen(root)) return 0;
            *strrchr(out, '/') = 0;
            continue;
        }
        if (strchr(part, ':')) return 0;
        char component[256];
        if (strlen(part) >= sizeof(component)) return 0;
        strcpy(component, part);
        int found = find_component(out, component, disc);
        if (found < 0 || (!found && !create)) return 0;
        size_t used = strlen(out);
        if (used + strlen(component) + 2 > PATH_MAX) return 0;
        out[used] = '/';
        strcpy(out + used + 1, component);
#ifndef __ORBIS__
        struct stat st;
        if (found && (lstat(out, &st) || S_ISLNK(st.st_mode))) return 0;
#endif
    }
    return 1;
}

int game_path(const char *win, char out[PATH_MAX]) {
    return resolve_game_path(win, out, 0);
}

static uint32_t attributes(const struct stat *st) {
    return S_ISDIR(st->st_mode) ? 0x10 : 0x20;
}

static int next_match(RecompCpu *cpu, struct Search *s, uint32_t output) {
    struct dirent *entry;
    while ((entry = readdir(s->dir))) {
        if (!strcmp(entry->d_name, ".") || !strcmp(entry->d_name, "..")) continue;
        if (strcmp(s->pattern, "*.*") && fnmatch(s->pattern, entry->d_name, FNM_CASEFOLD)) continue;
        struct stat st;
#ifdef __ORBIS__
        char path[PATH_MAX];
        int length=snprintf(path,sizeof(path),"%s/%s",s->directory,entry->d_name);
        if (entry->d_type==DT_LNK || length<0 || (size_t)length>=sizeof(path) || stat(path,&st)) continue;
#else
        if (fstatat(dirfd(s->dir), entry->d_name, &st, AT_SYMLINK_NOFOLLOW) || S_ISLNK(st.st_mode)) continue;
#endif
        memset(cpu->mem + output, 0, 320);
        mem_w32(cpu, output, attributes(&st));
        mem_w32(cpu, output + 28, (uint64_t)st.st_size >> 32);
        mem_w32(cpu, output + 32, st.st_size);
        strcpy((char *)cpu->mem + output + 44, entry->d_name);
        return 1;
    }
    return 0;
}

int file_call(RecompCpu *cpu, const char *name, uint32_t *error) {
    char path[PATH_MAX];
    if (API("GetTempPathA")) {
        const char tmp[] = "C:\\Atlantis\\Temp\\";
        if (ARG(0) < sizeof(tmp)) RET(2, sizeof(tmp));
        if (resolve_game_path("Temp", path, 1)) mkdir(path, 0700);
        memcpy(cpu->mem + ARG(1), tmp, sizeof(tmp));
        RET(2, sizeof(tmp)-1);
    }
    if (API("GetTempFileNameA")) {
        static uint32_t sequence = 1;
        uint32_t id = ARG(2);
        char *out = (char *)cpu->mem + ARG(3);
        for (unsigned attempt = 0; attempt < 65535; ++attempt) {
            if (!ARG(2)) id = 1 + (sequence++ % 65534);
            int length = snprintf(out, 260, "%s\\%.3s%04x.tmp", STR(0), STR(1), id & 0xffff);
            if (length >= 260 || !resolve_game_path(out, path, 1)) break;
            if (ARG(2)) RET(4, id);
            int fd = open(path, O_WRONLY | O_CREAT | O_EXCL, 0600);
            if (fd >= 0) { close(fd); RET(4, id); }
            if (errno != EEXIST) break;
        }
        *error = 5;
        RET(4, 0);
    }
    if (API("DeleteFileA")) RET(1, resolve_game_path(STR(0), path, 1) && !unlink(path));
    if (API("GetFullPathNameA")) {
        const char *input = STR(0);
        char full[PATH_MAX];
        int n = input[0] && input[1] == ':' ? snprintf(full, sizeof(full), "%s", input) :
            snprintf(full, sizeof(full), "C:\\Atlantis\\%s", input);
        if (n < 0 || (size_t)n >= sizeof(full)) RET(4, 0);
        if ((uint32_t)n >= ARG(1)) RET(4, n+1);
        uint32_t leaf = 0;
        for (int i=0; i<n; ++i) {
            if (full[i]=='/') full[i]='\\';
            if (full[i]=='\\') leaf = i+1;
        }
        memcpy(cpu->mem + ARG(2), full, n+1);
        if (ARG(3)) mem_w32(cpu, ARG(3), ARG(2)+leaf);
        RET(4, n);
    }
    if (API("SetCurrentDirectoryA")) {
        struct stat st;
        if (getenv("ATLANTIS_TRACE_FILES")) fprintf(stderr,"[chdir] %s\n",STR(0));
        if (!resolve_game_path(STR(0),path,0) || stat(path,&st) || !S_ISDIR(st.st_mode)) { *error=3; RET(1,0); }
        size_t prefix=strlen(GAME_ROOT);
#ifdef __ORBIS__
        size_t disc_prefix=strlen(ps4_assets->game);
        if (!strncmp(path,ps4_assets->game,disc_prefix) && (path[disc_prefix]=='/' || !path[disc_prefix]))
            prefix=disc_prefix;
#endif
        snprintf(current_dir,sizeof(current_dir),"C:\\Atlantis%s",path+prefix);
        for (char *p=current_dir;*p;++p) if (*p=='/') *p='\\';
        RET(1,1);
    }
    if (API("GetCurrentDirectoryA")) {
        size_t size=strlen(current_dir)+1;
        if (ARG(0)<size) RET(2,size);
        memcpy(cpu->mem+ARG(1),current_dir,size);
        RET(2,size-1);
    }
    if (API("GetFileAttributesA")) {
        struct stat st;
        if (!resolve_game_path(STR(0), path, 0) || stat(path, &st)) { *error = 2; RET(1, UINT32_MAX); }
        RET(1, attributes(&st));
    }
    if (API("FindFirstFileA")) {
        char pattern[PATH_MAX];
        if (strlen(STR(0)) >= sizeof(pattern)) RET(2, UINT32_MAX);
        strcpy(pattern, STR(0));
        char *base = pattern;
        for (char *p = pattern; *p; ++p) if (*p == '/' || *p == '\\') base = p+1;
        const char *dir = ".";
        if (base != pattern) { base[-1] = 0; dir = pattern; }
        for (size_t i = 0; i < sizeof(searches)/sizeof(*searches); ++i) {
            struct Search *s = &searches[i];
            if (s->dir) continue;
            if (!resolve_game_path(dir, s->directory, 0) || strlen(base) >= sizeof(s->pattern)) break;
            strcpy(s->pattern, base);
            s->dir = opendir(s->directory);
            if (!s->dir) break;
            if (next_match(cpu, s, ARG(1))) RET(2, 0x2000 + i);
            closedir(s->dir);
            s->dir = NULL;
            break;
        }
        *error = 2;
        RET(2, UINT32_MAX);
    }
    if (API("FindNextFileA") || API("FindClose")) {
        uint32_t i = ARG(0) - 0x2000;
        int valid = i < sizeof(searches)/sizeof(*searches) && searches[i].dir;
        if (API("FindClose")) {
            if (valid) { closedir(searches[i].dir); searches[i].dir = NULL; }
            RET(1, valid);
        }
        if (valid && next_match(cpu, &searches[i], ARG(1))) RET(2, 1);
        *error = 18;
        RET(2, 0);
    }
    if (API("CreateFileA")) {
        uint32_t access = ARG(1), disposition = ARG(4);
        int flags = access & 0x40000000u ? (access & 0x80000000u ? O_RDWR : O_WRONLY) : O_RDONLY;
        if (disposition == 1) flags |= O_CREAT | O_EXCL;
        if (disposition == 2) flags |= O_CREAT | O_TRUNC;
        if (disposition == 4) flags |= O_CREAT;
        if (disposition == 5) flags |= O_TRUNC;
        if (getenv("ATLANTIS_TRACE_FILES")) fprintf(stderr, "[open] %s (%u)\n", STR(0), disposition);
        if (resolve_game_path(STR(0), path, flags & (O_CREAT | O_TRUNC | O_WRONLY | O_RDWR))) {
            for (size_t i = 0; i < sizeof(files)/sizeof(*files); ++i) {
                if (files[i]) continue;
                int fd = open(path, flags | O_NOFOLLOW, 0600);
                if (fd < 0) break;
                files[i] = fdopen(fd, (flags & O_RDWR) ? "r+b" : (flags & O_WRONLY) ? "wb" : "rb");
                if (!files[i]) { close(fd); break; }
                RET(7, 0x3000 + i);
            }
        }
        *error = 2;
        RET(7, UINT32_MAX);
    }
    if (!(API("ReadFile") || API("WriteFile") || API("GetFileSize") || API("CloseHandle")
        || API("SetFilePointer") || API("FlushFileBuffers") || API("SetEndOfFile"))) return 0;
    uint32_t i = ARG(0) - 0x3000;
    if (i >= sizeof(files)/sizeof(*files) || !files[i]) return 0;
    FILE *f = files[i];
    if (API("CloseHandle")) { int ok = !fclose(f); files[i] = NULL; RET(1, ok); }
    if (API("FlushFileBuffers")) RET(1, !fflush(f));
    if (API("GetFileSize")) {
        struct stat st;
#ifdef __ORBIS__
        off_t pos=ftello(f);
        if (pos<0 || fseeko(f,0,SEEK_END)) RET(2,UINT32_MAX);
        st.st_size=ftello(f);
        if (fseeko(f,pos,SEEK_SET) || st.st_size<0) RET(2,UINT32_MAX);
#else
        if (fstat(fileno(f), &st)) RET(2, UINT32_MAX);
#endif
        if (ARG(1)) mem_w32(cpu, ARG(1), (uint64_t)st.st_size >> 32);
        RET(2, st.st_size);
    }
    if (API("SetFilePointer")) {
        uint32_t high = ARG(2);
        int64_t offset = high ? (int64_t)(((uint64_t)mem_r32(cpu, high)<<32) | ARG(1)) : (int32_t)ARG(1);
        if (ARG(3) > 2 || fseeko(f, offset, ARG(3))) RET(4, UINT32_MAX);
        off_t pos = ftello(f);
        if (high) mem_w32(cpu, high, (uint64_t)pos >> 32);
        *error = 0;
        RET(4, pos);
    }
    if (API("SetEndOfFile")) RET(1, !fflush(f) && !ftruncate(fileno(f), ftello(f)));
    size_t bytes = API("ReadFile") ? fread(cpu->mem + ARG(1), 1, ARG(2), f)
                                    : fwrite(cpu->mem + ARG(1), 1, ARG(2), f);
    if (ARG(3)) mem_w32(cpu, ARG(3), bytes);
    RET(5, !ferror(f));
}
