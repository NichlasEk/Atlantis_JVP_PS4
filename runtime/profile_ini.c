#define _GNU_SOURCE
#include "win32.h"
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <strings.h>
#include <sys/file.h>
#include <unistd.h>

/* Keep the game's original single-byte encoding and untouched lines on disk. */
typedef struct { char *section, *key, *value; } IniLine;

static char *trim(char *s) {
    while (isspace((unsigned char)*s)) ++s;
    char *end = s + strlen(s);
    while (end > s && isspace((unsigned char)end[-1])) --end;
    *end = 0;
    return s;
}

static IniLine parse(char *line) {
    IniLine entry = {0};
    char *s = trim(line);
    if (*s == '[') {
        char *end = strchr(s + 1, ']');
        if (end) { *end = 0; entry.section = trim(s + 1); }
    } else if (*s && *s != ';' && *s != '#') {
        char *eq = strchr(s, '=');
        if (eq) {
            *eq = 0;
            entry.key = trim(s);
            entry.value = trim(eq + 1);
            size_t n = strlen(entry.value);
            if (n >= 2 && (*entry.value == '"' || *entry.value == '\'') && entry.value[n-1] == *entry.value) {
                entry.value[n-1] = 0;
                ++entry.value;
            }
        }
    }
    return entry;
}

static unsigned read_value(const char *path, const char *section, const char *key,
                           const char *fallback, char *out, unsigned size) {
    if (!size) return 0;
    out[0] = 0;
    int list = !section || !key, in_section = 0, found = 0;
    unsigned used = 0;
    FILE *f = path ? fopen(path, "rb") : NULL;
    char *line = NULL;
    size_t cap = 0;
    while (f && getline(&line, &cap, f) >= 0) {
        IniLine e = parse(line);
        if (e.section) in_section = section && !strcasecmp(e.section, section);
        if (list) {
            const char *item = section ? (in_section ? e.key : NULL) : e.section;
            if (!item) continue;
            size_t n = strlen(item) + 1;
            if (n >= size - used) {
                memcpy(out + used, item, size - used - 1);
                out[size - 1] = 0;
                if (size >= 2) out[size - 2] = 0;
                used = size > 1 ? size - 2 : 0;
                break;
            }
            memcpy(out + used, item, n);
            used += n;
            out[used] = 0;
        } else if (in_section && e.key && !strcasecmp(e.key,key)) {
            used = snprintf(out,size,"%s",e.value);
            if (used >= size) used = size-1;
            found = 1;
            break;
        }
    }
    free(line);
    if (f) fclose(f);
    if (!list && !found && fallback) {
        size_t n = strlen(fallback);
        while (n && fallback[n-1] == ' ') --n;
        used = n < size ? (unsigned)n : size-1;
        memcpy(out,fallback,used);
        out[used] = 0;
    }
    if (list && !used && size > 1) out[1] = 0;
    return used;
}

static int write_value(const char *path, const char *section, const char *key, const char *value) {
    if (!section) return 1; /* Cache flush. All successful writes are synchronous. */
    char tmp[PATH_MAX], directory[PATH_MAX];
    if (snprintf(tmp,sizeof(tmp),"%s.XXXXXX",path) >= (int)sizeof(tmp)) return 0;
    strcpy(directory,path);
    char *leaf = strrchr(directory,'/');
    if (!leaf) return 0;
    *leaf = 0;
    int dir = open(directory,O_RDONLY | O_DIRECTORY);
    if (dir < 0) return 0;
    FILE *in = NULL, *out = NULL;
    int ok = 0, fd = -1;
    char *line = NULL;
    size_t cap = 0;
    if (flock(dir,LOCK_EX)) goto done;
    in = fopen(path,"rb");
    if (!in && errno != ENOENT) goto done;
    if (!in && (!key || !value)) { ok = 1; goto done; }
    fd = mkstemp(tmp);
    if (fd < 0) goto done;
    out = fdopen(fd,"wb");
    if (!out) { close(fd); goto done; }
    int in_section = 0, seen = 0, written = 0, needs_newline = 0;
    ssize_t n;
    while (in && (n = getline(&line,&cap,in)) >= 0) {
        char *copy = strdup(line);
        if (!copy) goto done;
        IniLine e = parse(copy);
        int keep = 1;
        if (e.section) {
            if (in_section && key && value && !written) {
                fprintf(out,"%s%s=%s\r\n",needs_newline ? "\r\n" : "",key,value);
                written = 1;
                needs_newline = 0;
            }
            in_section = !strcasecmp(e.section,section);
            seen |= in_section;
        }
        if (in_section && !key) keep = 0;
        if (in_section && key && e.key && !strcasecmp(e.key,key)) {
            keep = 0;
            if (value && !written) { fprintf(out,"%s=%s\r\n",key,value); written = 1; needs_newline = 0; }
        }
        free(copy);
        if (keep) {
            if (fwrite(line,1,(size_t)n,out) != (size_t)n) goto done;
            needs_newline = line[n-1] != '\n';
        }
    }
    if (in && ferror(in)) goto done;
    if (key && value && !written) {
        if (needs_newline) fputs("\r\n",out);
        if (!seen) fprintf(out,"[%s]\r\n",section);
        fprintf(out,"%s=%s\r\n",key,value);
    }
    ok = !ferror(out);
    if (fclose(out)) ok = 0;
    out = NULL;
    if (ok) ok = !rename(tmp,path);
done:
    if (out) fclose(out);
    if (fd >= 0 && !ok) unlink(tmp);
    free(line);
    if (in) fclose(in);
    close(dir);
    return ok;
}

static const char *str_arg(RecompCpu *cpu, unsigned i) {
    uint32_t addr = guest_arg(cpu,i);
    return addr ? (char *)cpu->mem+addr : NULL;
}

int profile_ini_call(RecompCpu *cpu, const char *name) {
    int write = !strcmp(name,"WritePrivateProfileStringA");
    int integer = !strcmp(name,"GetPrivateProfileIntA");
    if (!write && !integer && strcmp(name,"GetPrivateProfileStringA")) return 0;
    const char *section = str_arg(cpu,0), *key = str_arg(cpu,1);
    const char *file = str_arg(cpu,write || integer ? 3 : 5);
    char path[PATH_MAX];
    int resolved = file && resolve_game_path(file,path,write);
    if (getenv("ATLANTIS_TRACE_FILES") && file) fprintf(stderr,"[ini] %s %s\n",name,file);
    if (write) return guest_return(cpu,4,resolved && write_value(path,section,key,str_arg(cpu,2)));
    if (integer) {
        char text[64];
        unsigned n = read_value(resolved ? path : NULL, section,key,NULL,text,sizeof(text));
        uint32_t value = n ? (uint32_t)strtoll(text,NULL,!strncasecmp(text,"0x",2) ? 16 : 10) : guest_arg(cpu,2);
        return guest_return(cpu,4,value);
    }
    uint32_t dest = guest_arg(cpu,3), size = guest_arg(cpu,4);
    if (!dest || dest >= cpu->mem_size || size > cpu->mem_size-dest) return guest_return(cpu,6,0);
    unsigned n = read_value(resolved ? path : NULL,section,key,str_arg(cpu,2),(char *)cpu->mem+dest,size);
    return guest_return(cpu,6,n);
}
