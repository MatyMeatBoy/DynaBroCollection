/* Opt-in device sampling profiler (Linux).
 *
 * DYNA_SAMPLE_PROFILE=<path> arms ITIMER_PROF at DYNA_SAMPLE_HZ (default
 * 1000). Each SIGPROF records the interrupted thread id, PC and LR into a
 * fixed RAM buffer; nothing is written until exit, so the measured run does
 * no I/O. tools/sample_profile_report.py resolves the dump against the exact
 * binary with llvm-symbolizer. Off by default: no timer, no handler. */
#if defined(__linux__)
#define _GNU_SOURCE   /* before any system header */
#endif
#include <stdint.h>
/* Optional guest program counter published by the game adapter (every
 * platform links it; only the Linux sampler reads it). */
const volatile uint32_t *dyna_sample_guest_pc;

#if defined(__linux__)
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/time.h>
#include <sys/syscall.h>
#include <ucontext.h>
#include <unistd.h>
#include <stdint.h>

typedef struct { uint32_t tid, pc, lr, guest; } Sample;
enum { SAMPLE_CAP = 4u << 20 };   /* 48 MiB: >1 hour at 1 kHz */
static Sample *s_samples;
static volatile uint32_t s_count, s_dropped;
static char s_path[512];

static void on_prof(int sig, siginfo_t *info, void *context)
{
    (void)sig; (void)info;
    uint32_t n = __atomic_fetch_add(&s_count, 1u, __ATOMIC_RELAXED);
    if (n >= SAMPLE_CAP) { __atomic_fetch_add(&s_dropped, 1u, __ATOMIC_RELAXED); return; }
    ucontext_t *uc = (ucontext_t *)context;
    Sample *s = &s_samples[n];
    s->tid = (uint32_t)syscall(SYS_gettid);
    s->guest = dyna_sample_guest_pc ? *dyna_sample_guest_pc : 0;
#if defined(__arm__)
    s->pc = (uint32_t)uc->uc_mcontext.arm_pc;
    s->lr = (uint32_t)uc->uc_mcontext.arm_lr;
#elif defined(__aarch64__)
    s->pc = (uint32_t)uc->uc_mcontext.pc;
    s->lr = (uint32_t)uc->uc_mcontext.regs[30];
#elif defined(__x86_64__)
    s->pc = (uint32_t)uc->uc_mcontext.gregs[REG_RIP];
    s->lr = 0;
#else
    s->pc = s->lr = 0;
#endif
}

static void dump(void)
{
    struct itimerval off; memset(&off, 0, sizeof off);
    setitimer(ITIMER_PROF, &off, NULL);
    FILE *f = fopen(s_path, "w");
    if (!f) return;
    uint32_t n = s_count < SAMPLE_CAP ? s_count : SAMPLE_CAP;
    fprintf(f, "# dyna-sample-profile v1 pid=%d main_tid=%d samples=%u dropped=%u\n",
            (int)getpid(), (int)getpid(), n, s_dropped);
    /* Executable mappings, so addresses resolve for PIE and shared objects. */
    FILE *maps = fopen("/proc/self/maps", "r");
    if (maps) {
        char line[768];
        while (fgets(line, sizeof line, maps))
            if (strstr(line, " r-xp ") || strstr(line, " r-xs "))
                fprintf(f, "MAP %s", line);
        fclose(maps);
    }
    for (uint32_t i = 0; i < n; ++i)
        fprintf(f, "S %u %08x %08x %06x\n", s_samples[i].tid, s_samples[i].pc, s_samples[i].lr,
                s_samples[i].guest & 0xFFFFFFu);
    fclose(f);
    fprintf(stderr, "[sample-profile] %u samples (%u dropped) -> %s\n", n, s_dropped, s_path);
}

__attribute__((constructor))
static void sample_profiler_start(void)
{
    const char *path = getenv("DYNA_SAMPLE_PROFILE");
    if (!path || !*path || !strcmp(path, "0")) return;
    if (!strcmp(path, "1")) {   /* next to the session's other evidence */
        const char *dir = getenv("GENESIS_USER_DIR");
        snprintf(s_path, sizeof s_path, "%s/sample-profile.txt", dir && *dir ? dir : ".");
    } else snprintf(s_path, sizeof s_path, "%s", path);
    s_samples = (Sample *)calloc(SAMPLE_CAP, sizeof *s_samples);
    if (!s_samples) return;
    struct sigaction sa; memset(&sa, 0, sizeof sa);
    sa.sa_sigaction = on_prof;
    sa.sa_flags = SA_SIGINFO | SA_RESTART;
    sigemptyset(&sa.sa_mask);
    if (sigaction(SIGPROF, &sa, NULL)) return;
    const char *hz_env = getenv("DYNA_SAMPLE_HZ");
    long hz = hz_env ? strtol(hz_env, NULL, 10) : 1000;
    if (hz < 10) hz = 10; else if (hz > 10000) hz = 10000;
    struct itimerval t; memset(&t, 0, sizeof t);
    t.it_interval.tv_usec = 1000000 / hz;
    t.it_value = t.it_interval;
    atexit(dump);
    setitimer(ITIMER_PROF, &t, NULL);
}
#endif
