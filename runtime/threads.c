#include "win32.h"
#include <time.h>
#ifdef __ORBIS__
#include "context.h"
#else
#include <ucontext.h>
#endif

#define MAX_THREADS 32
enum { THREAD_BASE = 0x21000000, EVENT_BASE = 0x22000000 };
typedef struct {
    RecompCpu cpu;
#ifdef __ORBIS__
    Ps4Context context;
#else
    ucontext_t context;
#endif
    void *host_stack;
    uint32_t guest_stack, start, param, suspend, handle_open;
    uint64_t wake;
    int used, finished;
} Thread;

static Thread threads[MAX_THREADS];
static struct { int used, manual, signaled; } events[128];
static unsigned current;
static RecompCpu *primary;
static uint32_t thread_tls[MAX_THREADS][1088];
static uint32_t thread_errors[MAX_THREADS];
uint32_t *guest_tls(void) { return thread_tls[current]; }
uint32_t *guest_error(void) { return &thread_errors[current]; }

static uint64_t milliseconds(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec * 1000ull + t.tv_nsec / 1000000;
}

void guest_schedule(void) {
    if (!primary || primary->halted) return;
    Thread *old = &threads[current];
    for (;;) {
        uint64_t now = milliseconds(), soon = UINT64_MAX;
        for (unsigned n = 1; n <= MAX_THREADS; ++n) {
            unsigned next = (current+n) % MAX_THREADS;
            Thread *t = &threads[next];
            if (!t->used || t->finished || t->suspend) continue;
            if (t->wake > now) {
                if (t->wake < soon) soon = t->wake;
                continue;
            }
            if (next == current) return;
            current = next;
#ifdef __ORBIS__
            ps4_swap_context(&old->context, &t->context);
#else
            swapcontext(&old->context, &t->context);
#endif
            return;
        }
        if (soon == UINT64_MAX) {
            recomp_unimplemented(primary, 0, "guest thread deadlock");
            return;
        }
        uint64_t delay = soon-now;
        struct timespec ts = {(time_t)(delay/1000), (long)(delay%1000)*1000000};
        nanosleep(&ts, NULL);
    }
}

static void thread_entry(void) {
    Thread *t = &threads[current];
    RecompCpu *cpu = &t->cpu;
    push32(cpu, t->param);
    push32(cpu, RECOMP_RETURN_SENTINEL);
    recomp_call(cpu, t->start);
    if (cpu->halted && !t->finished) {
        primary->halted = 1;
        primary->exit_code = cpu->exit_code;
    }
    t->finished = 1;
    if (primary->halted) {
        current = 0;
#ifdef __ORBIS__
        ps4_swap_context(&t->context, &threads[0].context);
#else
        setcontext(&threads[0].context);
#endif
    }
    guest_schedule();
    abort();
}

#define API(s) (!strcmp(name, (s)))
#define ARG(i) guest_arg(cpu, (i))
#define RET(n, v) return guest_return(cpu, (n), (v))

int thread_call(RecompCpu *cpu, const char *name) {
    if (!primary) { primary = cpu; threads[0].used = 1; }
    if (API("GetCurrentThreadId")) RET(0, current+1);
    if (API("CreateThread")) {
        unsigned i = 1;
        while (i < MAX_THREADS && threads[i].used) ++i;
        if (i == MAX_THREADS) RET(6, 0);
        Thread *t = &threads[i];
        uint32_t bytes = ARG(1) ? ARG(1) : 1024*1024;
        if (bytes < 65536) bytes = 65536;
        t->guest_stack = recomp_heap_alloc(cpu, bytes, 1);
        t->host_stack = malloc(4*1024*1024);
        if (!t->guest_stack || !t->host_stack) RET(6, 0);
        t->cpu = *cpu;
        t->cpu.esp = t->guest_stack + bytes - 16;
        t->cpu.fs0 = UINT32_MAX;
        t->cpu.fs_teb = recomp_heap_alloc(cpu, 4096, 1);
        t->start = ARG(2);
        t->param = ARG(3);
        t->suspend = (ARG(4) & 4) != 0;
        t->used = t->handle_open = 1;
#ifdef __ORBIS__
        ps4_make_context(&t->context, t->host_stack, 4*1024*1024, thread_entry);
#else
        getcontext(&t->context);
        t->context.uc_link = NULL;
        t->context.uc_stack.ss_sp = t->host_stack;
        t->context.uc_stack.ss_size = 4*1024*1024;
        makecontext(&t->context, thread_entry, 0);
#endif
        if (ARG(5)) mem_w32(cpu, ARG(5), i+1);
        RET(6, THREAD_BASE+i);
    }
    if (API("SetThreadPriority")) RET(2, 1);
    if (API("ResumeThread") || API("SuspendThread")) {
        uint32_t i = ARG(0) - THREAD_BASE;
        if (i >= MAX_THREADS || !threads[i].handle_open) RET(1, UINT32_MAX);
        unsigned old = threads[i].suspend;
        if (API("SuspendThread")) ++threads[i].suspend;
        else if (old) --threads[i].suspend;
        RET(1, old);
    }
    if (API("Sleep")) {
        threads[current].wake = milliseconds() + ARG(0);
        guest_schedule();
        RET(1, 0);
    }
    if (API("CreateEventA")) {
        for (unsigned i = 0; i < 128; ++i) if (!events[i].used) {
            events[i].used = 1;
            events[i].manual = ARG(1);
            events[i].signaled = ARG(2);
            RET(4, EVENT_BASE+i);
        }
        RET(4, 0);
    }
    if (API("SetEvent") || API("ResetEvent")) {
        unsigned i = ARG(0)-EVENT_BASE;
        if (i >= 128 || !events[i].used) RET(1, 0);
        events[i].signaled = API("SetEvent");
        RET(1, 1);
    }
    if (API("WaitForSingleObject")) {
        uint32_t h = ARG(0), ms = ARG(1);
        uint64_t end = milliseconds() + ms;
        for (;;) {
            if (h-THREAD_BASE < MAX_THREADS && threads[h-THREAD_BASE].used) {
                if (threads[h-THREAD_BASE].finished) RET(2, 0);
            } else if (h-EVENT_BASE < 128 && events[h-EVENT_BASE].used) {
                unsigned i = h-EVENT_BASE;
                if (events[i].signaled) {
                    if (!events[i].manual) events[i].signaled = 0;
                    RET(2, 0);
                }
            } else RET(2, UINT32_MAX);
            if (cpu->halted || (ms != UINT32_MAX && milliseconds() >= end)) RET(2, 258);
            threads[current].wake = milliseconds()+1;
            guest_schedule();
        }
    }
    if (API("CloseHandle")) {
        uint32_t h = ARG(0);
        if (h-THREAD_BASE < MAX_THREADS) { threads[h-THREAD_BASE].handle_open = 0; RET(1, 1); }
        if (h-EVENT_BASE < 128) { events[h-EVENT_BASE].used = 0; RET(1, 1); }
    }
    if (API("ExitThread") && current) { threads[current].finished = 1; cpu->halted = 1; RET(1, 0); }
    return 0;
}
