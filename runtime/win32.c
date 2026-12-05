#include "win32.h"
#include <strings.h>
#include <iconv.h>
#include <locale.h>
#include <wctype.h>
#include <time.h>
#include <unistd.h>
#include <netdb.h>
#include <arpa/inet.h>

uint32_t recomp_ddraw_enumerate_a(RecompCpu *, uint32_t, uint32_t);
uint32_t recomp_ddraw_enumerate_ex_a(RecompCpu *, uint32_t, uint32_t, uint32_t);
uint32_t recomp_ddraw_create_ex(RecompCpu *, uint32_t, uint32_t, uint32_t, uint32_t);
int file_call(RecompCpu *, const char *, uint32_t *);
int resource_call(RecompCpu *, const char *);
int cd_command(RecompCpu *);
int miles_call(RecompCpu *,const char *);
int gdi_call(RecompCpu *, const char *);
int user_call(RecompCpu *, const char *);
int heap_call(RecompCpu *, const char *);
#define last_error (*guest_error())
#define tls (guest_tls())
static unsigned char tls_used[1088];
static uint32_t cmdline;
static const char command[] = "\"C:\\Atlantis\\lithtech.exe\" -rez myproj +renderdll d3d.ren +force1pass 0 windowTitle \"Atlantis - Jakten på väktarens bok\" +windowed 1";

#define API(s) (!strcmp(name, (s)))
#define ARG(i) guest_arg(cpu, (i))
#define RET(n, v) return guest_return(cpu, (n), (v))

static uint64_t performance_counter(void) {
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    return (uint64_t)now.tv_sec * 1000000 + now.tv_nsec / 1000;
}

uint32_t guest_tick_count(void) {
    return (uint32_t)(performance_counter() / 1000);
}

static int convert_text(RecompCpu *cpu, int wide_source) {
    uint32_t cp = ARG(0), src = ARG(2), dst = ARG(4), capacity = ARG(5);
    int32_t count = (int32_t)ARG(3);
    const char *encoding = cp == 65001 ? "UTF-8" : cp == 850 || cp == 1 ? "CP850" : "CP1252";
    int argc = wide_source ? 8 : 6;
    if (!src || count == 0 || count < -1 || src >= cpu->mem_size) RET(argc, 0);
    size_t width = wide_source ? 2 : 1;
    size_t available = (cpu->mem_size - src) / width;
    if (count == -1) {
        size_t n = 0;
        while (n < available && (wide_source ? mem_r16(cpu, src + n*2) : mem_r8(cpu, src + n))) ++n;
        if (n == available) RET(argc, 0);
        count = (int32_t)(n + 1);
    }
    if ((size_t)count > available) RET(argc, 0);
    size_t input_size = count * width, max = (size_t)count * 4;
    iconv_t conv = iconv_open(wide_source ? encoding : "UTF-16LE", wide_source ? "UTF-16LE" : encoding);
    if (conv == (iconv_t)-1) RET(argc, 0);
    char *result = malloc(max), *out = result, *in = (char *)cpu->mem + src;
    size_t left = max;
    int success = result && iconv(conv, &in, &input_size, &out, &left) != (size_t)-1;
    iconv_close(conv);
    size_t bytes = max - left, units = wide_source ? bytes : bytes / 2;
    if (success && capacity) {
        success = dst && dst < cpu->mem_size && bytes <= cpu->mem_size - dst && units <= capacity;
        if (success) memcpy(cpu->mem + dst, result, bytes);
    }
    if (wide_source && ARG(7)) mem_w32(cpu, ARG(7), 0);
    free(result);
    RET(argc, success ? units : 0);
}

static int process_call(RecompCpu *cpu, const char *name) {
    if (API("IsBadReadPtr") || API("IsBadWritePtr")) {
        uint32_t p=ARG(0), n=ARG(1);
        RET(2,n && (p<65536 || p>=cpu->mem_size || n>cpu->mem_size-p));
    }
    if (API("GetTimeZoneInformation")) {
        time_t now=time(NULL);
        struct tm local;
        localtime_r(&now,&local);
        uint32_t p=ARG(0);
        memset(cpu->mem+p,0,172);
        mem_w32(cpu,p,-(int32_t)(local.tm_gmtoff/60));
        RET(1,0);
    }
    if (API("GetSystemTimeAsFileTime") || API("GetSystemTime") || API("GetLocalTime")) {
        struct timespec now;
        clock_gettime(CLOCK_REALTIME, &now);
        uint32_t p = ARG(0);
        if (API("GetSystemTimeAsFileTime")) {
            uint64_t ticks = ((uint64_t)now.tv_sec + 11644473600ull) * 10000000 + now.tv_nsec / 100;
            mem_w64(cpu, p, ticks);
        } else {
            struct tm t;
            if (API("GetLocalTime")) localtime_r(&now.tv_sec, &t);
            else gmtime_r(&now.tv_sec, &t);
            const uint16_t fields[] = {t.tm_year+1900,t.tm_mon+1,t.tm_wday,t.tm_mday,
                t.tm_hour,t.tm_min,t.tm_sec,now.tv_nsec/1000000};
            memcpy(cpu->mem+p, fields, sizeof(fields));
        }
        RET(1,0);
    }
    if (API("OutputDebugStringA")) {
        if (ARG(0)) fprintf(stderr,"[LithTech] %.2048s\n",(char *)cpu->mem+ARG(0));
        RET(1,0);
    }
    if (API("SetUnhandledExceptionFilter")) {
        static uint32_t filter;
        uint32_t old = filter;
        filter = ARG(0);
        RET(1, old);
    }
    if (API("InterlockedIncrement") || API("InterlockedDecrement") || API("InterlockedExchange")) {
        uint32_t p = ARG(0), old = mem_r32(cpu, p);
        uint32_t value = API("InterlockedExchange") ? ARG(1) : old + (API("InterlockedIncrement") ? 1 : -1);
        mem_w32(cpu, p, value);
        if (API("InterlockedExchange")) RET(2, old);
        RET(1, value);
    }
    if (API("GetStringTypeW") || API("LCMapStringW")) {
        int classify = API("GetStringTypeW");
        unsigned offset = classify ? 0 : 1;
        uint32_t flags = ARG(offset), src = ARG(offset + 1), dest = ARG(offset + 3);
        int32_t count = (int32_t)ARG(offset + 2);
        if (!src || count == 0 || count < -1) RET(classify ? 4 : 6, 0);
        if (count < 0) {
            count = 0;
            while (mem_r16(cpu, src + 2u * count++)) {}
        }
        if (!classify && !ARG(5)) RET(6, count);
        if (!dest || (!classify && (uint32_t)count > ARG(5))) RET(classify ? 4 : 6, 0);
        static locale_t locale;
        if (!locale) locale = newlocale(LC_CTYPE_MASK, "C.UTF-8", NULL);
        if (!locale || (classify && flags != 1)) RET(classify ? 4 : 6, 0);
        for (int32_t i = 0; i < count; ++i) {
            wint_t c = mem_r16(cpu, src + i*2);
            uint16_t value = c;
            if (classify) {
                value = (iswupper_l(c, locale) ? 1 : 0) | (iswlower_l(c, locale) ? 2 : 0)
                    | (iswdigit_l(c, locale) ? 4 : 0) | (iswspace_l(c, locale) ? 8 : 0)
                    | (iswpunct_l(c, locale) ? 16 : 0) | (iswcntrl_l(c, locale) ? 32 : 0)
                    | (iswblank_l(c, locale) ? 64 : 0) | (iswxdigit_l(c, locale) ? 128 : 0)
                    | (iswalpha_l(c, locale) ? 256 : 0);
            } else if (flags & 0x100) value = towlower_l(c, locale);
            else if (flags & 0x200) value = towupper_l(c, locale);
            else RET(6, 0);
            mem_w16(cpu, dest + i*2, value);
        }
        RET(classify ? 4 : 6, classify ? 1 : count);
    }
    if (API("WideCharToMultiByte")) return convert_text(cpu, 1);
    if (API("MultiByteToWideChar")) return convert_text(cpu, 0);
    if (API("GetModuleFileNameA")) {
        const char path[] = "C:\\Atlantis\\lithtech.exe";
        uint32_t p = ARG(1), n = ARG(2);
        if (!p || !n || (ARG(0) && ARG(0) != 0x00400000)) RET(3, 0);
        uint32_t len = n < sizeof(path) ? n : sizeof(path);
        memcpy(cpu->mem + p, path, len);
        RET(3, n < sizeof(path) ? n : len - 1);
    }
    if (API("GetModuleHandleA") || API("LoadLibraryA")) {
        const char *module = ARG(0) ? (char *)cpu->mem + ARG(0) : "lithtech.exe";
        uint32_t base = guest_module(cpu, module, API("LoadLibraryA"));
        if (!base) last_error = 126;
        fprintf(stderr, "[module] %s -> 0x%08x\n", module, base);
        RET(1, base);
    }
    if (API("FreeLibrary")) {
        uint32_t module = ARG(0);
        int released = guest_free_module(cpu, module);
        if (!released) last_error = 6;
        if (getenv("ATLANTIS_TRACE_FILES"))
            fprintf(stderr, "[module] FreeLibrary(%08x) -> %d, caller %08x\n",
                    module, released, mem_r32(cpu, cpu->esp));
        RET(1, released);
    }
    if (API("GetProcAddress")) {
        uint32_t p = ARG(1), address = p > 0xffff ? guest_export(ARG(0), (char *)cpu->mem + p) : 0;
        if (!address) last_error = 127;
        RET(2, address);
    }
    if (API("GetTickCount")) RET(0, guest_tick_count());
    if (API("QueryPerformanceCounter") || API("QueryPerformanceFrequency")) {
        mem_w64(cpu, ARG(0), API("QueryPerformanceCounter") ? performance_counter() : 1000000);
        RET(1, 1);
    }
    if (API("GetVersion")) RET(0, (2195u << 16) | 5);
    if (API("GetVersionExA")) {
        uint32_t p = ARG(0), size = mem_r32(cpu, p);
        if (size != 148 && size != 156) RET(1, 0);
        memset(cpu->mem + p + 4, 0, size - 4);
        mem_w32(cpu, p + 4, 5);
        mem_w32(cpu, p + 12, 2195);
        mem_w32(cpu, p + 16, 2);
        RET(1, 1);
    }
    if (API("GetCommandLineA")) {
        if (!cmdline) {
            cmdline = recomp_heap_alloc(cpu, sizeof(command), 0);
            if (cmdline) memcpy(cpu->mem + cmdline, command, sizeof(command));
        }
        RET(0, cmdline);
    }
    if (API("GetStartupInfoA")) {
        uint32_t p = ARG(0);
        memset(cpu->mem + p, 0, 68);
        mem_w32(cpu, p, 68);
        RET(1, 0);
    }
    if (API("GetLastError")) RET(0, last_error);
    if (API("SetLastError")) { last_error = ARG(0); RET(1, 0); }
    if (API("TlsAlloc")) {
        for (unsigned i = 0; i < sizeof(tls_used); ++i) if (!tls_used[i]) {
            tls_used[i] = 1;
            tls[i] = 0;
            RET(0, i);
        }
        RET(0, UINT32_MAX);
    }
    if (API("TlsGetValue") || API("TlsSetValue") || API("TlsFree")) {
        uint32_t i = ARG(0);
        unsigned valid = i < sizeof(tls_used) && tls_used[i];
        last_error = valid ? 0 : 87;
        if (API("TlsGetValue")) RET(1, valid ? tls[i] : 0);
        if (API("TlsFree")) { if (valid) tls_used[i] = 0; RET(1, valid); }
        if (valid) tls[i] = ARG(1);
        RET(2, valid);
    }
    if (API("ExitProcess") || API("TerminateProcess")) {
        int terminate = API("TerminateProcess");
        if (terminate && ARG(0) != UINT32_MAX) { last_error = 6; RET(2, 0); }
        cpu->exit_code = ARG(terminate ? 1 : 0);
        cpu->halted = 1;
        RET(terminate ? 2 : 1, 1);
    }
    if (API("GetCurrentProcess")) RET(0, UINT32_MAX);
    if (API("GetCurrentThread")) RET(0, UINT32_MAX - 1);
    if (API("InitializeCriticalSection") || API("DeleteCriticalSection")) {
        memset(cpu->mem + ARG(0), 0, 24);
        RET(1, 0);
    }
    /* The current guest executor runs one thread. Track nested entry counts. */
    if (API("EnterCriticalSection") || API("LeaveCriticalSection")) {
        uint32_t pos = ARG(0) + 8;
        mem_w32(cpu, pos, mem_r32(cpu, pos) + (API("EnterCriticalSection") ? 1 : -1));
        RET(1, 0);
    }
    if (API("GetEnvironmentStrings") || API("GetEnvironmentStringsW")) {
        uint32_t p = recomp_heap_alloc(cpu, 4, 1);
        RET(0, p);
    }
    if (API("FreeEnvironmentStringsA") || API("FreeEnvironmentStringsW")) {
        recomp_heap_free(cpu, ARG(0));
        RET(1, 1);
    }
    if (API("GetStdHandle")) RET(1, 0x100u + (ARG(0) & 255));
    if (API("GetFileType")) RET(1, (ARG(0) >> 8) == 1 ? 2 : 1);
    if (API("SetHandleCount")) RET(1, ARG(0));
    if (API("GetACP")) RET(0, 1252);
    if (API("GetOEMCP")) RET(0, 850);
    if (API("GetCPInfo")) {
        uint32_t p = ARG(1);
        memset(cpu->mem + p, 0, 20);
        mem_w32(cpu, p, 1);
        mem_w8(cpu, p + 4, '?');
        RET(2, 1);
    }
    return 0;
}

int win32_call(RecompCpu *cpu, const char *symbol) {
    const char *name = strchr(symbol, '!');
    if (!name) return 0;
    ++name;
    /* PipeWire exposes a software stream rather than a legacy CD mixer device. */
    if (!strcasecmp(symbol,"WINMM.dll!mixerGetNumDevs")) RET(0,0);
    if (!strcasecmp(symbol,"WINMM.dll!mciSendCommandA")) return cd_command(cpu);
    if (!strncasecmp(symbol,"mss32.dll!",10)) return miles_call(cpu,name);
    if (!strcasecmp(symbol,"DDRAW.dll!DirectDrawEnumerateA"))
        RET(2,recomp_ddraw_enumerate_a(cpu,ARG(0),ARG(1)));
    if (!strcasecmp(symbol,"DDRAW.dll!DirectDrawEnumerateExA"))
        RET(3,recomp_ddraw_enumerate_ex_a(cpu,ARG(0),ARG(1),ARG(2)));
    if (!strcasecmp(symbol,"DDRAW.dll!DirectDrawCreateEx"))
        RET(4,recomp_ddraw_create_ex(cpu,ARG(0),ARG(1),ARG(2),ARG(3)));
    if (!strcasecmp(symbol,"DDRAW.dll!DirectDrawCreate"))
        RET(3,recomp_ddraw_create_ex(cpu,ARG(0),ARG(1),0,ARG(2)));
    if (!strcasecmp(symbol, "DINPUT.dll!DirectInputCreateA")) return create_input(cpu);
    if (!strncasecmp(symbol, "GDI32.dll!", 10)) return gdi_call(cpu, name);
    if (!strcasecmp(symbol,"WSOCK32.dll!ord#8") || !strcasecmp(symbol,"WSOCK32.dll!ord#14"))
        RET(1, htonl(ARG(0)));
    if (!strcasecmp(symbol,"WSOCK32.dll!ord#9") || !strcasecmp(symbol,"WSOCK32.dll!ord#15"))
        RET(1, htons(ARG(0)));
    if (!strcasecmp(symbol,"WSOCK32.dll!ord#10")) RET(1, inet_addr((char *)cpu->mem+ARG(0)));
    if (!strcasecmp(symbol,"WSOCK32.dll!ord#11")) {
        static uint32_t buf;
        uint32_t addr = ARG(0);
        if (!buf) buf = recomp_heap_alloc(cpu,INET_ADDRSTRLEN,1);
        RET(1, inet_ntop(AF_INET,&addr,(char *)cpu->mem+buf,INET_ADDRSTRLEN) ? buf : 0);
    }
    if (!strcasecmp(symbol, "WSOCK32.dll!ord#57")) RET(2, gethostname((char *)cpu->mem+ARG(0), ARG(1)));
    if (!strcasecmp(symbol, "WSOCK32.dll!ord#52")) {
        struct addrinfo hints = { .ai_family = AF_INET, .ai_socktype = SOCK_DGRAM }, *result = NULL;
        char *host = (char *)cpu->mem + ARG(0);
        if (getaddrinfo(host, NULL, &hints, &result)) RET(1, 0);
        unsigned count = 0;
        for (struct addrinfo *r=result; r; r=r->ai_next) ++count;
        size_t len = strlen(host) + 1;
        uint32_t p = recomp_heap_alloc(cpu, 24 + count*8 + len, 1);
        if (p) {
            uint32_t list = p + 20, addrs = list + (count+1)*4, text = addrs + count*4;
            mem_w32(cpu,p,text); mem_w32(cpu,p+4,p+16);
            mem_w16(cpu,p+8,2); mem_w16(cpu,p+10,4); mem_w32(cpu,p+12,list);
            strcpy((char *)cpu->mem+text,host);
            unsigned i=0;
            for (struct addrinfo *r=result; r; r=r->ai_next,++i) {
                mem_w32(cpu,list+4*i,addrs+4*i);
                memcpy(cpu->mem+addrs+4*i,&((struct sockaddr_in*)r->ai_addr)->sin_addr,4);
            }
        }
        freeaddrinfo(result);
        RET(1,p);
    }
    if (!strcasecmp(symbol, "WSOCK32.dll!ord#115")) {
        uint32_t version = ARG(0), p = ARG(1);
        memset(cpu->mem+p, 0, 400);
        mem_w16(cpu,p,version);
        mem_w16(cpu,p+2,0x0202);
        strcpy((char *)cpu->mem+p+4,"POSIX sockets");
        strcpy((char *)cpu->mem+p+261,"Running");
        RET(2, 0);
    }
    if (!strcasecmp(symbol, "WSOCK32.dll!ord#116")) RET(0, 0);
    /* The local single-player runtime has no installed DirectPlay service providers. */
    if (!strcasecmp(symbol, "DPLAYX.dll!ord#2")) RET(2, 0);
    static unsigned com_depth;
    if (!strcasecmp(symbol, "ole32.dll!CoInitialize")) RET(1, com_depth++ ? 1 : 0);
    if (!strcasecmp(symbol, "ole32.dll!CoUninitialize")) {
        if (com_depth) --com_depth;
        RET(0, 0);
    }
    if (!strncasecmp(symbol, "USER32.dll!", 11)) return resource_call(cpu, name) || user_call(cpu, name);
    if (!strcasecmp(symbol, "WINMM.dll!timeGetTime")) return process_call(cpu, "GetTickCount");
    if (!strncasecmp(symbol, "KERNEL32.dll!", 13))
        return thread_call(cpu, name) || profile_ini_call(cpu, name) || file_call(cpu, name, &last_error) || resource_call(cpu, name) || heap_call(cpu, name) || process_call(cpu, name);
    return 0;
}
