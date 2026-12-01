/*
 * ReflexOS — QNX 8.0 Deterministic Surgical Workstation & AI Runtime-Assurance Shield
 * File: target/cpu_storm_hog.c
 *
 * Empirical Priority-Preemption & Contention Benchmark on QNX 8.0:
 *   1. Attaches to lock-free POSIX Shared Memory (`/reflex_shm` via `shm_open` + `mmap`)
 *   2. Runs 4 CPU/cache stress threads at `SCHED_RR` Priority 10 when storm is enabled
 *   3. Runs a 5th `contended_control_probe` thread at Priority 10 attempting a 1 ms
 *      periodic control loop — measuring REAL empirical scheduling wakeup delay (`ClockCycles()`)
 *      under contention vs. Priority-63 `reflex-safety-core`!
 */

#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <stdatomic.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <pthread.h>
#include <sched.h>
#include <time.h>
#include <signal.h>
#include <math.h>
#include <sys/mman.h>

#include <sys/neutrino.h>
#include <sys/syspage.h>

#include "reflex_protocol.h"

#define NUM_HOG_THREADS 4
#define SCRATCH_BYTES   (64 * 1024)

static reflex_shm_t         *g_shm = NULL;
static volatile sig_atomic_t g_keep_running = 1;

static void on_sig(int sig) {
    (void)sig;
    g_keep_running = 0;
}

static inline uint64_t cycles_to_ns(uint64_t delta_cycles, uint64_t cps) {
    if (cps == 0) return 0;
    uint64_t sec = delta_cycles / cps;
    uint64_t rem = delta_cycles % cps;
    return sec * 1000000000ULL + (rem * 1000000000ULL) / cps;
}

static void set_low_rt_priority(void) {
    struct sched_param sp;
    memset(&sp, 0, sizeof(sp));
    sp.sched_priority = REFLEX_PRIO_CPU_HOG;
    pthread_setschedparam(pthread_self(), SCHED_RR, &sp);
}

static void *hog_worker(void *arg) {
    int worker_id = (int)(intptr_t)arg;
    set_low_rt_priority();

    uint8_t *buf = (uint8_t *)malloc(SCRATCH_BYTES);
    if (!buf) return NULL;
    memset(buf, (uint8_t)(worker_id + 1), SCRATCH_BYTES);

    volatile double acc = 1.0001 * (worker_id + 1);

    while (g_keep_running) {
        if (!g_shm || !atomic_load_explicit(&g_shm->storm_enabled, memory_order_relaxed)) {
            usleep(20000);
            continue;
        }

        /* Sustained ~12-18 ms compute slice before yielding at Priority 10 */
        for (int outer = 0; outer < 600; outer++) {
            for (size_t i = 0; i < SCRATCH_BYTES; i += 64) {
                buf[i] = (uint8_t)(buf[i] * 33U + (uint8_t)outer);
                acc = acc * 1.0000003 + (double)buf[i] * 0.00001;
                if (acc > 1e9) acc = 1.1;
            }
        }
        atomic_fetch_add_explicit(&g_shm->hog_iterations, 600ULL, memory_order_relaxed);
        sched_yield();
    }

    free(buf);
    return NULL;
}

/*
 * Empirical Contended Thread Probe (also at Priority 10, competing fairly with CPU load):
 * Measures how badly an unprioritized control thread stalls when sharing priority with compute load!
 */
static void *contended_control_probe(void *arg) {
    (void)arg;
    set_low_rt_priority();
    uint64_t cps = SYSPAGE_ENTRY(qtime)->cycles_per_sec;

    while (g_keep_running) {
        uint64_t t0 = ClockCycles();
        struct timespec req = { .tv_sec = 0, .tv_nsec = 1000000L }; /* Request 1.000 ms sleep */
        nanosleep(&req, NULL);
        uint64_t elapsed_ns = cycles_to_ns(ClockCycles() - t0, cps);

        uint64_t stall_ns = (elapsed_ns > 1000000ULL) ? (elapsed_ns - 1000000ULL) : 0ULL;
        if (g_shm) {
            atomic_store_explicit(&g_shm->contended_stall_ns, stall_ns, memory_order_relaxed);
            uint64_t prev_max = atomic_load_explicit(&g_shm->max_contended_stall_ns, memory_order_relaxed);
            if (stall_ns > prev_max) {
                atomic_store_explicit(&g_shm->max_contended_stall_ns, stall_ns, memory_order_relaxed);
            }
        }
    }
    return NULL;
}

int main(void) {
    signal(SIGINT, on_sig);
    signal(SIGTERM, on_sig);
    set_low_rt_priority();

    /* Attach to /reflex_shm created by reflex-safety-core */
    for (int retry = 0; retry < 50 && g_shm == NULL; retry++) {
        int fd = shm_open(REFLEX_SHM_NAME, O_RDWR, 0666);
        if (fd >= 0) {
            void *ptr = mmap(NULL, sizeof(reflex_shm_t), PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
            close(fd);
            if (ptr != MAP_FAILED) {
                g_shm = (reflex_shm_t *)ptr;
                break;
            }
        }
        usleep(50000);
    }

    pthread_t tids[NUM_HOG_THREADS];
    for (int i = 0; i < NUM_HOG_THREADS; i++) {
        pthread_create(&tids[i], NULL, hog_worker, (void *)(intptr_t)i);
    }
    pthread_t probe_tid;
    pthread_create(&probe_tid, NULL, contended_control_probe, NULL);

    printf("[cpu-storm-hog] Ready on QNX 8.0 (%d stress threads + 1 empirical stall probe @ prio=%d, SHM=%s)\n",
           NUM_HOG_THREADS, REFLEX_PRIO_CPU_HOG, g_shm ? REFLEX_SHM_NAME : "unmapped");
    fflush(stdout);

    while (g_keep_running) {
        if (g_shm) {
            uint32_t on = atomic_load_explicit(&g_shm->storm_enabled, memory_order_relaxed);
            atomic_store_explicit(&g_shm->hog_threads, on ? NUM_HOG_THREADS : 0U, memory_order_relaxed);
        }
        usleep(50000);
    }

    if (g_shm) munmap(g_shm, sizeof(*g_shm));
    return EXIT_SUCCESS;
}
