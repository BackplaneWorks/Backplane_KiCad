// SPDX-License-Identifier: GPL-3.0-or-later
// Linux/x86-64 exclusive PC sampler for separate, untimed profiling passes.
#define _GNU_SOURCE
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <signal.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdlib.h>
#include <time.h>
#include <ucontext.h>
#include <unistd.h>

#ifdef KPERF_UNWIND
#define UNW_LOCAL_ONLY
#include <libunwind.h>

struct trace {
    uint64_t event;
    uint64_t timestamp;
    uint64_t pc[48];
};

static atomic_uint event;
#endif

static int output = -1;
static int interval;
static atomic_int enabled;
static int (*create_thread)(pthread_t*, const pthread_attr_t*, void* (*)(void*), void*);

void perf_region(int active)
{
#ifdef KPERF_UNWIND
    if (active)
        atomic_fetch_add(&event, 1);
#endif
    atomic_store(&enabled, active);
}

static void sample(int sig, siginfo_t *info, void *ctx)
{
    int saved = errno;
    if (atomic_load(&enabled)) {
#ifdef KPERF_UNWIND
        // Start with the interrupted context. Subsequent IPs are return
        // addresses, so move them back inside the calling instruction.
        struct trace frame = { .event = atomic_load(&event) };
        struct timespec now;
        clock_gettime(CLOCK_MONOTONIC, &now);
        frame.timestamp = now.tv_sec * 1000000000ULL + now.tv_nsec;
        frame.pc[0] = ((ucontext_t*)ctx)->uc_mcontext.gregs[REG_RIP];
        unw_cursor_t cursor;
        if (!unw_init_local2(&cursor, (unw_context_t*)ctx, UNW_INIT_SIGNAL_FRAME)) {
            for (int i = 1; i < 48 && unw_step(&cursor) > 0; ++i) {
                unw_word_t ip;
                if (unw_get_reg(&cursor, UNW_REG_IP, &ip) || ip <= 1)
                    break;
                frame.pc[i] = ip - 1;
            }
        }
        if (write(output, &frame, sizeof(frame)) != sizeof(frame))
            _exit(123);
#else
        uint64_t pc = ((ucontext_t*)ctx)->uc_mcontext.gregs[REG_RIP];
        if (write(output, &pc, sizeof(pc)) != sizeof(pc))
            _exit(123);
#endif
    }
    errno = saved;
}

static timer_t start_timer(void)
{
    timer_t timer;
    struct sigevent event = { .sigev_notify = SIGEV_THREAD_ID, .sigev_signo = SIGPROF };
    event._sigev_un._tid = gettid();
    struct itimerspec period = { {0,interval}, {0,interval} };
    if (timer_create(CLOCK_THREAD_CPUTIME_ID, &event, &timer) ||
        timer_settime(timer, 0, &period, NULL))
        _exit(124);
    return timer;
}

struct task { void *(*entry)(void*); void *arg; };

static void stop_timer(void *p)
{
    timer_delete(*(timer_t*)p);
}

static void *run(void *p)
{
    struct task t = *(struct task*)p;
    free(p);
    timer_t timer = start_timer();
    void *result;
    pthread_cleanup_push(stop_timer, &timer);
    result = t.entry(t.arg);
    pthread_cleanup_pop(1);
    return result;
}

int pthread_create(pthread_t *id, const pthread_attr_t *attr, void *(*entry)(void*), void *arg)
{
    if (!create_thread)
        create_thread = dlsym(RTLD_NEXT, "pthread_create");
    if (output < 0)
        return create_thread(id, attr, entry, arg);
    struct task *t = malloc(sizeof(*t));
    if (!t)
        return ENOMEM;
    *t = (struct task){entry, arg};
    int rc = create_thread(id, attr, run, t);
    if (rc)
        free(t);
    return rc;
}

__attribute__((constructor)) static void init(void)
{
    char *path = getenv("KPERF_PCS");
    if (!path)
        return;
    create_thread = dlsym(RTLD_NEXT, "pthread_create");
#ifdef KPERF_UNWIND
    interval = 4000000;
    unw_set_caching_policy(unw_local_addr_space, UNW_CACHE_PER_THREAD);
#else
    interval = 1000000;
#endif
    struct sigaction action = { .sa_sigaction = sample, .sa_flags = SA_SIGINFO | SA_RESTART };
    output = open(path, O_WRONLY | O_CLOEXEC | O_CREAT | O_EXCL, 0600);
    if (output < 0 || sigaction(SIGPROF, &action, NULL))
        _exit(125);
    perf_region(!getenv("KPERF_STAGE"));
    start_timer();
}
