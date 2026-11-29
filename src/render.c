/* blockmap: text report and Graphviz export.
 * SPDX-License-Identifier: Apache-2.0 */
#include "model.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

typedef struct { char *out; size_t len, used; int overflow; } buf_t;

static void put(buf_t *b, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(b->out + b->used, b->used < b->len ? b->len - b->used : 0, fmt, ap);
    va_end(ap);
    if (n < 0 || b->used + (size_t)n >= b->len) { b->overflow = 1; return; }
    b->used += (size_t)n;
}

static void label(const bm_snapshot_t *s, int i, char *out, size_t len)
{
    const bm_thread_t *t = &s->threads[i];
    if (t->name[0]) snprintf(out, len, "%s/%s (%d-%d)", bm_proc_name(s, t->pid), t->name, t->pid, t->tid);
    else snprintf(out, len, "%s (%d-%d)", bm_proc_name(s, t->pid), t->pid, t->tid);
}

static const char *why(const bm_thread_t *t)
{
    switch (t->block) {
    case BM_SEND: return "sent, not yet received by";
    case BM_REPLY: return "waiting for a reply from";
    case BM_JOIN: return "joining";
    case BM_MUTEX: return "waiting for a mutex held by";
    default: return "waiting on";
    }
}

int bm_render_text(const bm_snapshot_t *s, const bm_analysis_t *a, char *out, size_t outlen)
{
    buf_t b = { out, outlen, 0, 0 };
    char l1[128], l2[128];
    int waiting = 0;
    if (outlen) out[0] = '\0';
    for (size_t i = 0; i < a->n; i++) waiting += a->nodes[i].ncand > 0;
    put(&b, "blockmap: %zu threads in %zu processes, %d waiting on another thread\n", s->nthreads, s->nprocs, waiting);

    if (a->deadlocked_threads) {
        put(&b, "\nDEADLOCK: %d threads can never run again\n", a->deadlocked_threads);
        for (size_t i = 0; i < a->n; i++) {
            const bm_node_t *n = &a->nodes[i];
            if (!n->deadlocked) continue;
            label(s, (int)i, l1, sizeof l1);
            put(&b, "  %s prio %d  %s ", l1, s->threads[i].prio, why(&s->threads[i]));
            for (int k = 0; k < n->ncand; k++) {
                label(s, n->cand[k], l2, sizeof l2);
                put(&b, "%s%s", k ? " or " : "", l2);
            }
            put(&b, "%s\n", n->deadlock_certain ? "" : "  [server thread inferred]");
        }
    }

    if (a->inversions) {
        put(&b, "\nPRIORITY INVERSION: %d\n", a->inversions);
        for (size_t i = 0; i < a->n; i++) {
            const bm_node_t *n = &a->nodes[i];
            if (n->inversion_holder < 0) continue;
            label(s, (int)i, l1, sizeof l1);
            label(s, n->inversion_holder, l2, sizeof l2);
            put(&b, "  %s at prio %d is stuck behind %s running at prio %d\n", l1, s->threads[i].prio, l2,
                s->threads[n->inversion_holder].prio);
        }
    }

    put(&b, "\nWAITING\n");
    int shown = 0;
    for (size_t i = 0; i < a->n; i++) {
        const bm_node_t *n = &a->nodes[i];
        if (n->ncand == 0 || n->deadlocked) continue;
        label(s, (int)i, l1, sizeof l1);
        put(&b, "  %s prio %d  %s ", l1, s->threads[i].prio, why(&s->threads[i]));
        for (int k = 0; k < n->ncand; k++) {
            label(s, n->cand[k], l2, sizeof l2);
            put(&b, "%s%s", k ? " or " : "", l2);
        }
        put(&b, "\n");
        shown++;
    }
    if (!shown) put(&b, "  (none outside the deadlock)\n");

    int best = -1;
    for (size_t i = 0; i < a->n; i++)
        if (a->nodes[i].chain_len > 1 && (best < 0 || a->nodes[i].chain_len > a->nodes[best].chain_len)) best = (int)i;
    if (best >= 0) {
        label(s, best, l1, sizeof l1);
        put(&b, "\nBOTTLENECK: %d threads are waiting behind %s\n", a->nodes[best].chain_len, l1);
    }
    return b.overflow ? -1 : (int)b.used;
}

int bm_render_dot(const bm_snapshot_t *s, const bm_analysis_t *a, char *out, size_t outlen)
{
    buf_t b = { out, outlen, 0, 0 };
    char l[128];
    if (outlen) out[0] = '\0';
    put(&b, "digraph blockmap {\n  rankdir=LR;\n  node [shape=box, fontname=\"monospace\"];\n");
    for (size_t i = 0; i < a->n; i++) {
        const bm_node_t *n = &a->nodes[i];
        int target = 0;
        for (size_t j = 0; j < a->n && !target; j++)
            for (int k = 0; k < a->nodes[j].ncand; k++)
                if (a->nodes[j].cand[k] == (int)i) { target = 1; break; }
        if (n->ncand == 0 && !target) continue;      /* leave uninvolved threads out */
        label(s, (int)i, l, sizeof l);
        put(&b, "  t%zu [label=\"%s\\n%s prio %d\"%s];\n", i, l, s->threads[i].state, s->threads[i].prio,
            n->deadlocked ? ", color=red, penwidth=2" : (n->inversion_holder >= 0 ? ", color=orange, penwidth=2" : ""));
        for (int k = 0; k < n->ncand; k++)
            put(&b, "  t%zu -> t%d [label=\"%s\"%s];\n", i, n->cand[k],
                s->threads[i].block == BM_SEND ? "send" : s->threads[i].block == BM_REPLY ? "reply" :
                s->threads[i].block == BM_JOIN ? "join" : "mutex",
                n->certain ? "" : ", style=dashed");
    }
    put(&b, "}\n");
    return b.overflow ? -1 : (int)b.used;
}
