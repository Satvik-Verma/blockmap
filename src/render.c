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

static void put_cands(buf_t *b, const bm_snapshot_t *s, const bm_node_t *n, const bm_thread_t *t)
{
    char l2[128];
    if (n->ncand == 0) {
        put(b, "%s (%d): request held by the server, no thread working on it", bm_proc_name(s, t->on_pid), t->on_pid);
        return;
    }
    if (n->ncand > 1) put(b, "%s (%d), one of %d threads: ", bm_proc_name(s, t->on_pid), t->on_pid, n->ncand);
    for (int k = 0; k < n->ncand && k < 3; k++) {
        label(s, n->cand[k], l2, sizeof l2);
        put(b, "%s%s", k ? ", " : "", n->ncand > 1 ? strchr(l2, '(') : l2);
    }
    if (n->ncand > 3) put(b, " and %d more", n->ncand - 3);
}

static void put_age(buf_t *b, const bm_thread_t *t)
{
    /* From a tenth of a second up, so every line of a fresh incident carries its age. */
    if (t->blocked_ms >= 100) put(b, "  for %d.%d s", t->blocked_ms / 1000, (t->blocked_ms % 1000) / 100);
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
    for (size_t i = 0; i < a->n; i++)
        waiting += a->nodes[i].ncand > 0 || s->threads[i].block == BM_SEND || s->threads[i].block == BM_REPLY;
    put(&b, "blockmap: %zu threads in %zu processes, %d waiting on another thread or server\n", s->nthreads, s->nprocs, waiting);

    if (a->deadlocked_threads) {
        if (a->deadlocks > 1)
            put(&b, "\nDEADLOCK: %d threads can never run again, in %d separate deadlocks\n", a->deadlocked_threads, a->deadlocks);
        else
            put(&b, "\nDEADLOCK: %d threads can never run again\n", a->deadlocked_threads);
        for (int g = 1; g <= a->deadlocks; g++) {
            if (a->deadlocks > 1) {
                int members = 0;
                for (size_t i = 0; i < a->n; i++) members += a->nodes[i].deadlock_group == g;
                put(&b, " deadlock %d of %d: %d threads\n", g, a->deadlocks, members);
            }
            for (size_t i = 0; i < a->n; i++) {
                const bm_node_t *n = &a->nodes[i];
                if (n->deadlock_group != g) continue;
                label(s, (int)i, l1, sizeof l1);
                put(&b, "  %s prio %d  %s ", l1, s->threads[i].prio, why(&s->threads[i]));
                put_cands(&b, s, n, &s->threads[i]);
                put_age(&b, &s->threads[i]);
                if (n->fresh) put(&b, "  NEW");
                put(&b, "%s\n", n->deadlock_certain ? "" : "  [server thread inferred]");
            }
        }
    }

    if (a->inversions) {
        put(&b, "\nPRIORITY INVERSION: %d\n", a->inversions);
        for (size_t i = 0; i < a->n; i++) {
            const bm_node_t *n = &a->nodes[i];
            if (n->inversion_holder < 0) continue;
            label(s, (int)i, l1, sizeof l1);
            label(s, n->inversion_holder, l2, sizeof l2);
            put(&b, "  %s at prio %d is stuck behind %s, ready to run at prio %d%s\n", l1, s->threads[i].prio, l2,
                s->threads[n->inversion_holder].prio, n->certain ? "" : "  [server thread inferred]");
        }
    }

    put(&b, "\nWAITING\n");
    int shown = 0;
    /* Longest-blocked first: the thread stuck the longest is usually the story. */
    int order[4096];
    int no = 0;
    for (size_t i = 0; i < a->n && no < 4096; i++) {
        const bm_node_t *n = &a->nodes[i];
        const bm_thread_t *t = &s->threads[i];
        int msg = t->block == BM_SEND || t->block == BM_REPLY;
        if (n->deadlocked || (n->ncand == 0 && !msg)) continue;
        int j = no++;
        while (j > 0 && s->threads[order[j - 1]].blocked_ms < t->blocked_ms) { order[j] = order[j - 1]; j--; }
        order[j] = (int)i;
    }
    for (int o = 0; o < no; o++) {
        int i = order[o];
        const bm_node_t *n = &a->nodes[i];
        const bm_thread_t *t = &s->threads[i];
        int msg = t->block == BM_SEND || t->block == BM_REPLY;
        label(s, i, l1, sizeof l1);
        put(&b, "  %s prio %d  %s ", l1, t->prio, why(t));
        if (msg) put_cands(&b, s, n, t);
        else { label(s, n->cand[0], l2, sizeof l2); put(&b, "%s", l2); }
        put_age(&b, t);
        if (n->fresh) put(&b, "  NEW");
        put(&b, "\n");
        shown++;
    }
    if (!shown) put(&b, "  (none outside the deadlock)\n");

    int best = -1;
    for (size_t i = 0; i < a->n; i++)
        if (a->nodes[i].chain_len > 1 && (best < 0 || a->nodes[i].chain_len > a->nodes[best].chain_len)) best = (int)i;
    if (best >= 0) {
        label(s, best, l1, sizeof l1);
        put(&b, "\nBOTTLENECK: %d threads are waiting behind %s%s\n", a->nodes[best].chain_len, l1,
            a->nodes[best].deadlocked ? " (itself in the deadlock above)" : "");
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

int bm_wrap(const char *in, int width, char *out, size_t outlen)
{
    buf_t b = { out, outlen, 0, 0 };
    const int indent = 6;
    if (outlen) out[0] = '\0';
    if (width < 40) width = 40;
    while (*in) {
        size_t len = strcspn(in, "\n");
        const char *line = in;
        int first = 1;
        while ((int)len + (first ? 0 : indent) > width) {
            int room = width - (first ? 0 : indent);
            int cut = room;
            while (cut > room / 2 && line[cut] != ' ') cut--;
            if (line[cut] != ' ') cut = room;                 /* no space: hard cut */
            put(&b, "%*s%.*s\n", first ? 0 : indent, "", cut, line);
            line += cut;
            len -= (size_t)cut;
            while (len && *line == ' ') { line++; len--; }
            first = 0;
        }
        put(&b, "%*s%.*s", first ? 0 : indent, "", (int)len, line);
        in = line + len;
        if (*in == '\n') { put(&b, "\n"); in++; }
    }
    return b.overflow ? -1 : (int)b.used;
}

/* JSON for test rigs and CI. One object; stable keys; strings escaped. */
static void put_jstr(buf_t *b, const char *str)
{
    put(b, "\"");
    for (const unsigned char *p = (const unsigned char *)str; *p; p++) {
        if (*p == '"' || *p == '\\') put(b, "\\%c", *p);
        else if (*p < 0x20) put(b, "\\u%04x", *p);
        else put(b, "%c", *p);
    }
    put(b, "\"");
}

static void put_jthread(buf_t *b, const bm_snapshot_t *s, int i)
{
    const bm_thread_t *t = &s->threads[i];
    put(b, "{\"pid\":%d,\"tid\":%d,\"process\":", t->pid, t->tid);
    put_jstr(b, bm_proc_name(s, t->pid));
    put(b, ",\"name\":");
    put_jstr(b, t->name);
    put(b, ",\"state\":");
    put_jstr(b, t->state);
    put(b, ",\"prio\":%d,\"real_prio\":%d,\"blocked_ms\":%d}", t->prio, t->real_prio, t->blocked_ms);
}

static const char *jkind(const bm_thread_t *t)
{
    switch (t->block) {
    case BM_SEND: return "send";
    case BM_REPLY: return "reply";
    case BM_JOIN: return "join";
    case BM_MUTEX: return "mutex";
    default: return "other";
    }
}

int bm_render_json(const bm_snapshot_t *s, const bm_analysis_t *a, char *out, size_t outlen)
{
    buf_t b = { out, outlen, 0, 0 };
    if (outlen) out[0] = '\0';
    put(&b, "{\"threads\":%zu,\"processes\":%zu,\"deadlocked_threads\":%d,\"deadlocks\":%d,\"inversions\":%d,\"ok\":%s,",
        s->nthreads, s->nprocs, a->deadlocked_threads, a->deadlocks, a->inversions, (a->deadlocked_threads || a->inversions) ? "false" : "true");

    put(&b, "\"waits\":[");
    int first = 1;
    for (size_t i = 0; i < a->n; i++) {
        const bm_node_t *n = &a->nodes[i];
        const bm_thread_t *t = &s->threads[i];
        int msg = t->block == BM_SEND || t->block == BM_REPLY;
        if (n->ncand == 0 && !msg) continue;
        put(&b, "%s{\"thread\":", first ? "" : ",");
        first = 0;
        put_jthread(&b, s, (int)i);
        put(&b, ",\"kind\":\"%s\",\"certain\":%s,\"deadlocked\":%s,\"deadlock_group\":%d,", jkind(t), n->certain ? "true" : "false", n->deadlocked ? "true" : "false", n->deadlock_group);
        if (msg) {
            put(&b, "\"server_pid\":%d,\"server_process\":", t->on_pid);
            put_jstr(&b, bm_proc_name(s, t->on_pid));
            put(&b, ",\"channel\":%d,", t->on_id);
        }
        put(&b, "\"waits_on\":[");
        for (int k = 0; k < n->ncand; k++) { if (k) put(&b, ","); put_jthread(&b, s, n->cand[k]); }
        put(&b, "]");
        if (n->inversion_holder >= 0) { put(&b, ",\"inversion_behind\":"); put_jthread(&b, s, n->inversion_holder); }
        put(&b, "}");
    }
    put(&b, "],");

    int best = -1;
    for (size_t i = 0; i < a->n; i++)
        if (a->nodes[i].chain_len > 1 && (best < 0 || a->nodes[i].chain_len > a->nodes[best].chain_len)) best = (int)i;
    if (best >= 0) {
        put(&b, "\"bottleneck\":{\"waiting\":%d,\"deadlocked\":%s,\"thread\":", a->nodes[best].chain_len,
            a->nodes[best].deadlocked ? "true" : "false");
        put_jthread(&b, s, best);
        put(&b, "}");
    } else {
        put(&b, "\"bottleneck\":null");
    }
    put(&b, "}\n");
    return b.overflow ? -1 : (int)b.used;
}
