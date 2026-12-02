/* blockmap: data model shared by the QNX collector and the portable analysis code.
 * SPDX-License-Identifier: Apache-2.0 */
#ifndef BLOCKMAP_MODEL_H
#define BLOCKMAP_MODEL_H

#include <stddef.h>
#include <stdint.h>

#define BM_NAME_MAX 48
#define BM_MAX_CAND 16

/* What a thread is blocked on, reduced to what the wait-for graph needs. */
typedef enum {
    BM_NONE = 0,   /* running, ready, or blocked on something no other thread "holds" (sleep, interrupt...) */
    BM_SEND,       /* MsgSend() issued, server has not received yet: waits on (pid, chid) */
    BM_REPLY,      /* server received, has not replied: waits on (pid, chid) */
    BM_RECEIVE,    /* MsgReceive() on own channel chid: an idle server thread */
    BM_JOIN,       /* pthread_join() on thread tid of the same process */
    BM_MUTEX       /* pthread_mutex_lock(): waits on the owner (pid, tid), if the collector found it */
} bm_block_t;

typedef struct {
    int32_t pid;
    int32_t tid;
    char state[16];        /* state name as the kernel reports it, e.g. "REPLY" */
    int prio;              /* effective priority (possibly boosted by inheritance) */
    int real_prio;         /* priority without boosting */
    int32_t blocked_ms;    /* how long it has been blocked, in ms; -1 if not known */
    bm_block_t block;
    int32_t on_pid;        /* SEND/REPLY: server pid. MUTEX: owner pid (0 = unknown) */
    int32_t on_id;         /* SEND/REPLY/RECEIVE: chid. JOIN: tid. MUTEX: owner tid (0 = unknown) */
    uint64_t addr;         /* MUTEX: address of the mutex */
    char name[BM_NAME_MAX];
} bm_thread_t;

typedef struct {
    int32_t pid;
    char name[BM_NAME_MAX];
} bm_proc_t;

typedef struct {
    bm_proc_t *procs;
    size_t nprocs, cap_procs;
    bm_thread_t *threads;
    size_t nthreads, cap_threads;
} bm_snapshot_t;

/* Result of analysis, one entry per thread, same index as snapshot.threads. */
typedef struct {
    int ncand;                 /* threads that could unblock this one (0 if not waiting on a thread) */
    int cand[BM_MAX_CAND];     /* indexes into snapshot.threads */
    int certain;               /* 1 when exactly one thread can unblock it */
    int deadlocked;            /* 1 when nothing that could unblock it can ever run */
    int deadlock_certain;      /* 1 when that conclusion used only certain edges */
    int deadlock_group;        /* 1..deadlocks: which separate deadlock it is in (0 if none) */
    int inversion_holder;      /* index of the lower-priority thread it is stuck behind, or -1 */
    int chain_len;             /* number of waiters stacked behind this thread, transitively */
    int fresh;                 /* watch mode: this wait was not there at the previous refresh */
} bm_node_t;

typedef struct {
    bm_node_t *nodes;
    size_t n;
    int deadlocked_threads;
    int deadlocks;             /* separate deadlocks: groups of stuck threads with no wait between them */
    int inversions;
} bm_analysis_t;

/* snapshot.c */
void bm_snapshot_init(bm_snapshot_t *s);
void bm_snapshot_free(bm_snapshot_t *s);
bm_thread_t *bm_add_thread(bm_snapshot_t *s);
bm_proc_t *bm_add_proc(bm_snapshot_t *s, int32_t pid, const char *name);
const char *bm_proc_name(const bm_snapshot_t *s, int32_t pid);
int bm_snapshot_parse(bm_snapshot_t *s, const char *text, char *err, size_t errlen);
int bm_snapshot_write(const bm_snapshot_t *s, char *out, size_t outlen);

/* graph.c */
int bm_analyse(const bm_snapshot_t *s, bm_analysis_t *a);
void bm_analysis_free(bm_analysis_t *a);

/* watch.c: mark waits that are new since the previous refresh */
typedef struct { int32_t pid, tid, on_pid, on_id; int block; } bm_wait_key_t;
size_t bm_wait_keys(const bm_snapshot_t *s, const bm_analysis_t *a, bm_wait_key_t *keys, size_t max);
void bm_mark_fresh(const bm_snapshot_t *s, bm_analysis_t *a, const bm_wait_key_t *prev, size_t nprev);

/* render.c */
int bm_render_text(const bm_snapshot_t *s, const bm_analysis_t *a, char *out, size_t outlen);
int bm_render_dot(const bm_snapshot_t *s, const bm_analysis_t *a, char *out, size_t outlen);
int bm_render_json(const bm_snapshot_t *s, const bm_analysis_t *a, char *out, size_t outlen);
/* Wrap lines longer than `width` at a space, continuing with a 6-space indent. */
int bm_wrap(const char *in, int width, char *out, size_t outlen);

#endif
