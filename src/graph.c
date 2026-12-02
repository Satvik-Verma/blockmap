/* blockmap: wait-for graph, deadlock detection and priority-inversion detection.
 *
 * Edges ("who could unblock this thread"):
 *   JOIN            the joined thread. Certain.
 *   MUTEX           the owner, when the collector could read it. Certain.
 *   SEND / REPLY    the kernel tells us the server (pid, chid) but not which server thread
 *                   (QNX 8.0 deprecated last_chid; it reads -1). Candidates are the server's
 *                   threads that are not idle in MsgReceive() and not interrupt threads. One
 *                   candidate: certain. Several: a set of possibilities. None: the server has
 *                   parked the request (a blocking read, say) and no thread is working on it.
 *
 * Deadlock: the largest set S of waiting threads such that every candidate of every member
 * is itself in S. Nobody outside S can release anyone inside, so S can never run again.
 * This is exact for certain edges and conservative for uncertain ones (a thread is only
 * reported when *all* its possible unblockers are stuck).
 *
 * A message candidate that is itself waiting (certainly) on the client cannot be the thread
 * that replies, so it is dropped, unless every candidate is: then that is a deadlock and
 * all are kept.
 *
 * Priority inversion: follow certain edges from a waiter to the thread at the end of its
 * chain. If that thread runs at a lower effective priority than the waiter, inheritance did
 * not carry the waiter's priority (a fixed-priority channel, a non-inheriting lock, or a
 * boost that has not happened yet because the client is still SEND-blocked).
 * With several possible repliers: reported when every one of them runs below the waiter's
 * priority and at least one is READY (wants the CPU and is not getting it). Had inheritance
 * worked, the thread holding the message would run at the waiter's priority.
 * SPDX-License-Identifier: Apache-2.0 */
#include "model.h"

#include <stdlib.h>
#include <string.h>

static int find_thread(const bm_snapshot_t *s, int32_t pid, int32_t tid)
{
    for (size_t i = 0; i < s->nthreads; i++)
        if (s->threads[i].pid == pid && s->threads[i].tid == tid) return (int)i;
    return -1;
}

static void add_cand(bm_node_t *n, int idx)
{
    if (n->ncand < BM_MAX_CAND) n->cand[n->ncand++] = idx;
}

static void server_candidates(const bm_snapshot_t *s, const bm_thread_t *t, bm_node_t *n)
{
    for (size_t i = 0; i < s->nthreads; i++) {
        const bm_thread_t *c = &s->threads[i];
        if (c->pid != t->on_pid || c == t) continue;
        if (c->block == BM_RECEIVE) continue;                 /* idle server thread: holds nothing */
        if (strcmp(c->state, "INTR") == 0) continue;          /* interrupt thread: not serving clients */
        add_cand(n, (int)i);
    }
}

int bm_analyse(const bm_snapshot_t *s, bm_analysis_t *a)
{
    size_t n = s->nthreads;
    memset(a, 0, sizeof *a);
    a->n = n;
    a->nodes = calloc(n ? n : 1, sizeof *a->nodes);
    if (!a->nodes) return -1;

    /* 1. Edges. */
    for (size_t i = 0; i < n; i++) {
        const bm_thread_t *t = &s->threads[i];
        bm_node_t *nd = &a->nodes[i];
        nd->inversion_holder = -1;
        int idx;
        switch (t->block) {
        case BM_JOIN:
            if ((idx = find_thread(s, t->pid, t->on_id)) >= 0 && idx != (int)i) add_cand(nd, idx);
            break;
        case BM_MUTEX:
            if (t->on_id > 0 && (idx = find_thread(s, t->on_pid ? t->on_pid : t->pid, t->on_id)) >= 0 && idx != (int)i)
                add_cand(nd, idx);
            break;
        case BM_SEND:
        case BM_REPLY:
            server_candidates(s, t, nd);
            break;
        default:
            break;
        }
        nd->certain = nd->ncand == 1;
    }

    /* 1b. Drop message candidates that are waiting on the client itself. */
    for (size_t i = 0; i < n; i++) {
        bm_node_t *nd = &a->nodes[i];
        int msg = s->threads[i].block == BM_SEND || s->threads[i].block == BM_REPLY;
        if (!msg || nd->ncand < 2) continue;
        int keep[BM_MAX_CAND], nk = 0;
        for (int k = 0; k < nd->ncand; k++) {
            const bm_node_t *c = &a->nodes[nd->cand[k]];
            if (!(c->certain && c->cand[0] == (int)i)) keep[nk++] = nd->cand[k];
        }
        if (nk == 0 || nk == nd->ncand) continue;
        memcpy(nd->cand, keep, (size_t)nk * sizeof keep[0]);
        nd->ncand = nk;
        nd->certain = nk == 1;
    }

    /* 2. Deadlock: shrink S until every member's candidates are all inside S. */
    char *in = calloc(n ? n : 1, 1);
    if (!in) { free(a->nodes); a->nodes = NULL; return -1; }
    for (size_t i = 0; i < n; i++) in[i] = a->nodes[i].ncand > 0;
    for (int changed = 1; changed;) {
        changed = 0;
        for (size_t i = 0; i < n; i++) {
            if (!in[i]) continue;
            for (int k = 0; k < a->nodes[i].ncand; k++)
                if (!in[a->nodes[i].cand[k]]) { in[i] = 0; changed = 1; break; }
        }
    }
    /* Certain when the member and everything it leans on used single-candidate edges:
     * start from "certain edge" and drop members that lean on an uncertain member. */
    for (size_t i = 0; i < n; i++) {
        a->nodes[i].deadlocked = in[i];
        a->nodes[i].deadlock_certain = in[i] && a->nodes[i].certain;
    }
    for (int changed = 1; changed;) {
        changed = 0;
        for (size_t i = 0; i < n; i++) {
            bm_node_t *nd = &a->nodes[i];
            if (nd->deadlock_certain && !a->nodes[nd->cand[0]].deadlock_certain) { nd->deadlock_certain = 0; changed = 1; }
        }
    }
    for (size_t i = 0; i < n; i++) a->deadlocked_threads += in[i];
    free(in);

    /* 2b. Separate deadlocks: stuck threads joined by a wait are one deadlock; two cycles that
     *     share no thread and no wait are two, and are reported apart. Label by flood fill
     *     over the wait edges in both directions, numbering in thread order. */
    for (size_t i = 0; i < n; i++) {
        if (!a->nodes[i].deadlocked || a->nodes[i].deadlock_group) continue;
        int g = ++a->deadlocks;
        a->nodes[i].deadlock_group = g;
        for (int grew = 1; grew;) {
            grew = 0;
            for (size_t j = 0; j < n; j++) {
                bm_node_t *nd = &a->nodes[j];
                if (!nd->deadlocked) continue;
                for (int k = 0; k < nd->ncand; k++) {
                    bm_node_t *c = &a->nodes[nd->cand[k]];
                    if (nd->deadlock_group == g && !c->deadlock_group) { c->deadlock_group = g; grew = 1; }
                    else if (c->deadlock_group == g && !nd->deadlock_group) { nd->deadlock_group = g; grew = 1; }
                }
            }
        }
    }

    /* 3. Priority inversion along certain edges (not reported inside a deadlock: there the
     *    problem is the cycle, not the priority). */
    for (size_t i = 0; i < n; i++) {
        bm_node_t *nd = &a->nodes[i];
        if (nd->deadlocked || nd->ncand == 0) continue;
        if (!nd->certain) {
            int top = -1, ready = -1;
            for (int k = 0; k < nd->ncand; k++) {
                const bm_thread_t *c = &s->threads[nd->cand[k]];
                if (top < 0 || c->prio > s->threads[top].prio) top = nd->cand[k];
                /* The starved one is the lowest-priority READY candidate: a higher one would be running. */
                if (strcmp(c->state, "READY") == 0 && (ready < 0 || c->prio < s->threads[ready].prio)) ready = nd->cand[k];
            }
            if (ready >= 0 && s->threads[top].prio < s->threads[i].prio) { nd->inversion_holder = ready; a->inversions++; }
            continue;
        }
        int cur = nd->cand[0];
        for (size_t hops = 0; hops < n && a->nodes[cur].certain; hops++) cur = a->nodes[cur].cand[0];
        if (s->threads[cur].prio < s->threads[i].prio) { nd->inversion_holder = cur; a->inversions++; }
    }

    /* 4. Chain length: how many threads wait, directly or not, behind each thread
     *    (certain edges only). Walk from every waiter and credit each thread it passes. */
    size_t *seen = calloc(n ? n : 1, sizeof *seen);          /* seen[t] == i + 1: walk i already credited t */
    if (!seen) { free(a->nodes); a->nodes = NULL; return -1; }
    for (size_t i = 0; i < n; i++) {
        if (!a->nodes[i].certain) continue;
        int cur = (int)i;
        seen[i] = i + 1;
        while (a->nodes[cur].certain) {
            cur = a->nodes[cur].cand[0];
            if (seen[cur] == i + 1) break;      /* went round a cycle: credit each thread once */
            seen[cur] = i + 1;
            a->nodes[cur].chain_len++;
        }
    }
    free(seen);
    return 0;
}

void bm_analysis_free(bm_analysis_t *a)
{
    free(a->nodes);
    memset(a, 0, sizeof *a);
}
