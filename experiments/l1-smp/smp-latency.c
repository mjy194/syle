#define _GNU_SOURCE
#include <errno.h>
#include <inttypes.h>
#include <pthread.h>
#include <sched.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#ifdef SMP_LATENCY_TRACE
#include <sys/mount.h>
#endif

enum { samples_per_cpu = 64, period_ns = 4000000 };
static pthread_mutex_t start_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t start_ready = PTHREAD_COND_INITIALIZER;
static pthread_cond_t workers_ready = PTHREAD_COND_INITIALIZER;
static unsigned ready;
static int affinity_failed;
static int64_t start_ns;
static int64_t samples[SMP_VCPUS * samples_per_cpu];
#ifdef SMP_LATENCY_FRESH
static uint64_t missed_periods[SMP_VCPUS];
#endif

#ifdef SMP_LATENCY_TRACE
static struct {
    uint64_t host_span, guest_wait;
    unsigned already_due;
} timings[SMP_VCPUS];

static uint64_t trace_mark(unsigned cpu, unsigned phase)
{
    const uint32_t leaf = UINT32_C(0x4f53594c);
    uint32_t a = leaf, b, c = phase, d;
    __asm__ volatile("cpuid" : "+a"(a), "=b"(b), "+c"(c), "=d"(d) :: "memory");
    return a == leaf && d == cpu ? ((uint64_t)c << 32) | b : 0;
}

static int read_runqueue_ns(uint64_t *wait)
{
    FILE *file = fopen("/proc/thread-self/schedstat", "r");
    if (!file)
        return 0;
    uint64_t run;
    int good = fscanf(file, "%" SCNu64 " %" SCNu64, &run, wait) == 2;
    fclose(file);
    return good;
}
#endif

static int64_t monotonic_ns(void)
{
    struct timespec now;
    if (clock_gettime(CLOCK_MONOTONIC, &now))
        return -1;
    return now.tv_sec * INT64_C(1000000000) + now.tv_nsec;
}

static void *measure(void *data)
{
    unsigned cpu = *(const unsigned *)data;
    cpu_set_t mask;
    CPU_ZERO(&mask);
    CPU_SET(cpu, &mask);
    int pinned = sched_setaffinity(0, sizeof(mask), &mask) == 0;
#if defined(SMP_LATENCY_TRACE) && defined(SMP_LATENCY_FRESH)
    uint64_t before_wait, after_wait;
    pinned = pinned && read_runqueue_ns(&before_wait);
#endif
    pthread_mutex_lock(&start_lock);
    affinity_failed |= !pinned;
    ++ready;
    pthread_cond_signal(&workers_ready);
    while (!start_ns)
        pthread_cond_wait(&start_ready, &start_lock);
    int64_t deadline = start_ns;
    pthread_mutex_unlock(&start_lock);
    if (deadline < 0)
        return data;

#ifdef SMP_LATENCY_TRACE
#ifndef SMP_LATENCY_FRESH
    uint64_t before_wait, after_wait;
    if (!read_runqueue_ns(&before_wait))
        return data;
#endif
    uint64_t begin = trace_mark(cpu, 1);
    if (!begin)
        return data;
#endif
#if defined(SMP_LATENCY_TRACE) || defined(SMP_LATENCY_FRESH)
    int64_t previous = monotonic_ns();
    if (previous < 0)
        return data;
#endif
    for (unsigned i = 0; i < samples_per_cpu; ++i) {
        deadline += period_ns;
#ifdef SMP_LATENCY_FRESH
        /* Keep the shared phase and count expired periods before asking
         * the kernel to sleep until the next future deadline. */
        if (previous >= deadline) {
            uint64_t missed = (previous - deadline) / period_ns + 1;
            missed_periods[cpu] += missed;
            deadline += (int64_t)missed * period_ns;
        }
#endif
#ifdef SMP_LATENCY_TRACE
        timings[cpu].already_due += previous >= deadline;
#endif
        const struct timespec wake = { deadline / 1000000000, deadline % 1000000000 };
        int error;
        do {
            error = clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &wake, NULL);
        } while (error == EINTR);
        int64_t now = monotonic_ns();
        if (error || now < deadline || sched_getcpu() != (int)cpu)
            return data;
        samples[cpu * samples_per_cpu + i] = now - deadline;
#if defined(SMP_LATENCY_TRACE) || defined(SMP_LATENCY_FRESH)
        previous = now;
#endif
    }
#ifdef SMP_LATENCY_TRACE
    uint64_t end = trace_mark(cpu, 2);
    if (end < begin || !read_runqueue_ns(&after_wait) || after_wait < before_wait)
        return data;
    timings[cpu].host_span = (end - begin) * 100;
    timings[cpu].guest_wait = after_wait - before_wait;
#endif
    return NULL;
}

static int compare(const void *a, const void *b)
{
    int64_t left = *(const int64_t *)a, right = *(const int64_t *)b;
    return (left > right) - (left < right);
}

#ifdef SMP_TSC_WATCH
static int report_clocksource(unsigned phase)
{
    char source[32];
    FILE *file = fopen("/sys/devices/system/clocksource/clocksource0/current_clocksource", "r");
    if (!file)
        return 0;
    int good = fscanf(file, "%31s", source) == 1;
    fclose(file);
    if (good)
        printf("SMP_TSC_WATCH phase=%u source=%s\n", phase, source);
    return good;
}

static int watch_clocksource(void)
{
    cpu_set_t mask;
    CPU_ZERO(&mask);
    CPU_SET(0, &mask);
    if (sched_setaffinity(0, sizeof(mask), &mask) || !report_clocksource(1))
        return 0;
    /* A 500 ms watchdog interval needs 64 s to visit 128 online CPUs. */
    const int64_t start = monotonic_ns();
    if (start < 0)
        return 0;
    const int64_t deadline = start + INT64_C(70000000000);
    const struct timespec wake = { deadline / 1000000000, deadline % 1000000000 };
    int error;
    do {
        error = clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &wake, NULL);
    } while (error == EINTR);
    const int64_t end = monotonic_ns();
    if (error || end < deadline || !report_clocksource(2))
        return 0;
    printf("SMP_TSC_WATCH elapsed_ns=%" PRId64 "\n", end - start);
    return 1;
}
#endif

int smp_latency(void)
{
#ifdef SMP_LATENCY_TRACE
    if (mount("proc", "/proc", "proc", 0, NULL)) {
        perror("SMP_LATENCY mount proc");
        return 0;
    }
#endif
    unsigned ids[SMP_VCPUS], created = 0;
    pthread_t workers[SMP_VCPUS];
    for (unsigned cpu = 0; cpu < SMP_VCPUS; ++cpu) {
        ids[cpu] = cpu;
        int error = pthread_create(&workers[cpu], NULL, measure, &ids[cpu]);
        if (error) {
            fprintf(stderr, "SMP_LATENCY worker %u: %s\n", cpu, strerror(error));
            break;
        }
        ++created;
    }
    pthread_mutex_lock(&start_lock);
    while (ready < created)
        pthread_cond_wait(&workers_ready, &start_lock);
    int64_t now = monotonic_ns();
    int ok = created == SMP_VCPUS && !affinity_failed && now >= 0;
    start_ns = ok ? now + INT64_C(200000000) : -1;
    pthread_cond_broadcast(&start_ready);
    pthread_mutex_unlock(&start_lock);
    for (unsigned cpu = 0; cpu < created; ++cpu) {
        void *result;
        if (pthread_join(workers[cpu], &result) || result) {
            fprintf(stderr, "SMP_LATENCY worker %u did not finish\n", cpu);
            ok = 0;
        }
    }
    if (!ok)
        return 0;

    unsigned total = SMP_VCPUS * samples_per_cpu;
    unsigned over_period = 0;
#ifdef SMP_LATENCY_FRESH
    uint64_t total_missed = 0;
#endif
    for (unsigned cpu = 0; cpu < SMP_VCPUS; ++cpu) {
        int64_t max_ns = 0;
        unsigned late = 0;
        for (unsigned i = 0; i < samples_per_cpu; ++i) {
            int64_t delay = samples[cpu * samples_per_cpu + i];
            if (delay > max_ns)
                max_ns = delay;
            late += delay >= period_ns;
        }
        over_period += late;
        printf("SMP_LATENCY_CPU cpu=%u samples=%u max_ns=%" PRId64 " over_period=%u\n",
               cpu, samples_per_cpu, max_ns, late);
#ifdef SMP_LATENCY_TRACE
        printf("SMP_LATENCY_TRACE cpu=%u host_span_ns=%" PRIu64 " guest_wait_ns=%" PRIu64
               " already_due=%u\n", cpu, timings[cpu].host_span, timings[cpu].guest_wait,
               timings[cpu].already_due);
#endif
#ifdef SMP_LATENCY_FRESH
        total_missed += missed_periods[cpu];
        printf("SMP_LATENCY_GRID cpu=%u missed=%" PRIu64 "\n", cpu, missed_periods[cpu]);
#endif
    }
    qsort(samples, total, sizeof(samples[0]), compare);
    printf("SMP_LATENCY cpus=%u period_ns=%u samples=%u p50_ns=%" PRId64 " p99_ns=%" PRId64
           " max_ns=%" PRId64 " over_period=%u\n",
           SMP_VCPUS, period_ns, total, samples[(total + 1) / 2 - 1],
           samples[(99 * total + 99) / 100 - 1], samples[total - 1], over_period);
#ifdef SMP_LATENCY_FRESH
    printf("SMP_LATENCY_GRID total_missed=%" PRIu64 "\n", total_missed);
#endif
#ifdef SMP_TSC_WATCH
    return watch_clocksource();
#else
    return 1;
#endif
}
