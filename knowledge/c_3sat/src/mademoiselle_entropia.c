/* Full port of ~/Rust/Mademoiselle-Entropia/src/true_rnd.rs (order of chaos).
 * Global byte state, 4 operations split over -m-threads pthreads, and the
 * Lazy-style u64 prefetch thread. Shared state is mutex-guarded. */
#include "sat.h"
#include <pthread.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#define ME_STATE_DIR "/dev/shm/c_3sat"
#define ME_STATE_FILE "/dev/shm/c_3sat/rnd"

static uint8_t me_byte = 8;
static pthread_mutex_t me_mu = PTHREAD_MUTEX_INITIALIZER;
static atomic_int me_u64_ready = 0;
static uint64_t me_u64_cache = 0;
static pthread_mutex_t me_cache_mu = PTHREAD_MUTEX_INITIALIZER;

static uint8_t me_rotl8(uint8_t v, unsigned n) { n &= 7u; return (uint8_t)((v << n) | (v >> ((8u - n) & 7u))); }
static uint8_t me_rotr8(uint8_t v, unsigned n) { n &= 7u; return (uint8_t)((v >> n) | (v << ((8u - n) & 7u))); }

static uint8_t me_step(uint8_t seed, int op, int has_seed) {
    pthread_mutex_lock(&me_mu);
    if (me_byte == 0) me_byte = 23;
    switch (op) {
        case 0: /* xor */
            me_byte ^= me_rotl8(me_byte, has_seed ? (unsigned)seed : 7u);
            break;
        case 1: /* add */
            me_byte = (uint8_t)(me_byte + (has_seed ? seed : me_rotr8(me_byte, 5)));
            break;
        case 2: /* rotate_left: Some(x) was a no-op in source */
            if (!has_seed) me_byte ^= me_rotl8(me_byte, 3);
            break;
        case 3: /* mul */
            me_byte = (uint8_t)(me_byte * (has_seed ? seed : me_rotl8(me_byte, 3)));
            break;
        default: /* ret */
            break;
    }
    { uint8_t r = me_byte; pthread_mutex_unlock(&me_mu); return r; }
}

/* Rust order: xor 157, add 153, mul 83, rotate_left 57. */
static const int ME_OP[4] = { 0, 1, 3, 2 };
static const int ME_CNT[4] = { 157, 153, 83, 57 };

typedef struct { uint8_t seed; int idx[4]; int nops; } MeJob;

static void *me_worker(void *p) {
    MeJob *j = (MeJob *)p;
    for (int k = 0; k < j->nops; k++) {
        int o = j->idx[k];
        for (int i = 0; i < ME_CNT[o]; i++) me_step(j->seed, ME_OP[o], 1);
    }
    return NULL;
}

static uint8_t me_get_u8(uint8_t seed) {
    /* Split the 4 Rust worker loops round-robin over g_me_threads threads. */
    int nt = g_me_threads < 1 ? 1 : g_me_threads > 4 ? 4 : g_me_threads;
    pthread_t th[4];
    MeJob jobs[4];
    for (int t = 0; t < nt; t++) {
        jobs[t].seed = seed;
        jobs[t].nops = 0;
        for (int o = t; o < 4; o += nt) jobs[t].idx[jobs[t].nops++] = o;
        if (pthread_create(&th[t], NULL, me_worker, &jobs[t]) != 0) me_worker(&jobs[t]);
    }
    for (int t = 0; t < nt; t++) pthread_join(th[t], NULL);
    return me_step(0, 0, 0); /* ret */
}

static uint64_t me_make_u64(void) {
    /* __get_true_rnd_u64 */
    uint8_t b = me_get_u8(47);
    uint64_t v = 0;
    for (int i = 0; i < 8; i++) {
        b = me_get_u8(b);
        v += (uint64_t)b << i;
    }
    return v;
}

static void *me_prefetch_u64(void *p) {
    (void)p;
    uint64_t v = me_make_u64();
    pthread_mutex_lock(&me_cache_mu);
    me_u64_cache = v;
    atomic_store(&me_u64_ready, 1);
    pthread_mutex_unlock(&me_cache_mu);
    return NULL;
}

static void me_save_state(void) {
    mkdir(ME_STATE_DIR, 0700);
    FILE *f = fopen(ME_STATE_FILE, "wb");
    if (!f) return;
    pthread_mutex_lock(&me_mu);
    fputc(me_byte, f);
    pthread_mutex_unlock(&me_mu);
    fclose(f);
}

static int me_state_hooked = 0;

void me_rng_reset(void) {
    /* Continue from the saved byte when present; otherwise start at 8. */
    pthread_mutex_lock(&me_mu);
    FILE *f = fopen(ME_STATE_FILE, "rb");
    int c = f ? fgetc(f) : EOF;
    if (f) fclose(f);
    me_byte = (c == EOF) ? 8 : (uint8_t)c;
    pthread_mutex_unlock(&me_mu);
    if (!me_state_hooked) { atexit(me_save_state); me_state_hooked = 1; }
    pthread_mutex_lock(&me_cache_mu);
    me_u64_cache = me_make_u64();
    atomic_store(&me_u64_ready, 1);
    pthread_mutex_unlock(&me_cache_mu);
}

uint64_t me_rng_next_u64(void) {
    /* get_true_rnd_u64: return cached, spawn thread to compute next. */
    pthread_mutex_lock(&me_cache_mu);
    if (!atomic_load(&me_u64_ready)) {
        me_u64_cache = me_make_u64();
        atomic_store(&me_u64_ready, 1);
    }
    uint64_t ret = me_u64_cache;
    atomic_store(&me_u64_ready, 0);
    pthread_mutex_unlock(&me_cache_mu);

    pthread_t t;
    if (pthread_create(&t, NULL, me_prefetch_u64, NULL) == 0) pthread_detach(t);
    return ret;
}
