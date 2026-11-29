/* blockmap: snapshot container and its line-based text format.
 *
 *   P <pid> <name>
 *   T <pid> <tid> <STATE> <prio> <real_prio> <last_chid> <blocked> [thread name]
 *
 * <blocked> is one of:  -   send:<pid>:<chid>   reply:<pid>:<chid>   recv:<chid>
 *                       join:<tid>   mutex:<owner pid>:<owner tid>:<hex addr>
 * Lines starting with # and blank lines are ignored.
 * SPDX-License-Identifier: Apache-2.0 */
#include "model.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void bm_snapshot_init(bm_snapshot_t *s) { memset(s, 0, sizeof *s); }

void bm_snapshot_free(bm_snapshot_t *s)
{
    free(s->procs);
    free(s->threads);
    memset(s, 0, sizeof *s);
}

bm_thread_t *bm_add_thread(bm_snapshot_t *s)
{
    if (s->nthreads == s->cap_threads) {
        size_t cap = s->cap_threads ? s->cap_threads * 2 : 64;
        bm_thread_t *p = realloc(s->threads, cap * sizeof *p);
        if (!p) return NULL;
        s->threads = p;
        s->cap_threads = cap;
    }
    bm_thread_t *t = &s->threads[s->nthreads++];
    memset(t, 0, sizeof *t);
    t->last_chid = -1;
    return t;
}

bm_proc_t *bm_add_proc(bm_snapshot_t *s, int32_t pid, const char *name)
{
    if (s->nprocs == s->cap_procs) {
        size_t cap = s->cap_procs ? s->cap_procs * 2 : 32;
        bm_proc_t *p = realloc(s->procs, cap * sizeof *p);
        if (!p) return NULL;
        s->procs = p;
        s->cap_procs = cap;
    }
    bm_proc_t *p = &s->procs[s->nprocs++];
    p->pid = pid;
    snprintf(p->name, sizeof p->name, "%s", name ? name : "");
    return p;
}

const char *bm_proc_name(const bm_snapshot_t *s, int32_t pid)
{
    for (size_t i = 0; i < s->nprocs; i++)
        if (s->procs[i].pid == pid) return s->procs[i].name;
    return "?";
}

static int parse_blocked(const char *tok, bm_thread_t *t)
{
    long a, b;
    unsigned long long addr;
    if (strcmp(tok, "-") == 0) { t->block = BM_NONE; return 0; }
    if (sscanf(tok, "send:%ld:%ld", &a, &b) == 2) { t->block = BM_SEND; t->on_pid = (int32_t)a; t->on_id = (int32_t)b; return 0; }
    if (sscanf(tok, "reply:%ld:%ld", &a, &b) == 2) { t->block = BM_REPLY; t->on_pid = (int32_t)a; t->on_id = (int32_t)b; return 0; }
    if (sscanf(tok, "recv:%ld", &a) == 1) { t->block = BM_RECEIVE; t->on_id = (int32_t)a; return 0; }
    if (sscanf(tok, "join:%ld", &a) == 1) { t->block = BM_JOIN; t->on_id = (int32_t)a; return 0; }
    if (sscanf(tok, "mutex:%ld:%ld:%llx", &a, &b, &addr) == 3) {
        t->block = BM_MUTEX; t->on_pid = (int32_t)a; t->on_id = (int32_t)b; t->addr = addr; return 0;
    }
    return -1;
}

int bm_snapshot_parse(bm_snapshot_t *s, const char *text, char *err, size_t errlen)
{
    int lineno = 0;
    const char *p = text;
    while (*p) {
        char line[256];
        size_t len = strcspn(p, "\n");
        size_t n = len < sizeof line - 1 ? len : sizeof line - 1;
        memcpy(line, p, n);
        line[n] = '\0';
        p += len + (p[len] == '\n');
        lineno++;
        if (n && line[n - 1] == '\r') line[n - 1] = '\0';
        if (line[0] == '\0' || line[0] == '#') continue;

        if (line[0] == 'P' && line[1] == ' ') {
            long pid; int off = 0;
            if (sscanf(line + 2, "%ld %n", &pid, &off) < 1 || off == 0 || line[2 + off] == '\0') goto bad;
            if (!bm_add_proc(s, (int32_t)pid, line + 2 + off)) goto oom;
        } else if (line[0] == 'T' && line[1] == ' ') {
            long pid, tid, last; int prio, real, off = 0;
            char state[16], blocked[64];
            if (sscanf(line + 2, "%ld %ld %15s %d %d %ld %63s %n", &pid, &tid, state, &prio, &real, &last, blocked, &off) < 7) goto bad;
            bm_thread_t *t = bm_add_thread(s);
            if (!t) goto oom;
            t->pid = (int32_t)pid; t->tid = (int32_t)tid; t->prio = prio; t->real_prio = real; t->last_chid = (int32_t)last;
            snprintf(t->state, sizeof t->state, "%s", state);
            if (parse_blocked(blocked, t) != 0) { s->nthreads--; goto bad; }
            if (off > 0) snprintf(t->name, sizeof t->name, "%s", line + 2 + off);
        } else {
            goto bad;
        }
        continue;
bad:
        if (err) snprintf(err, errlen, "line %d: cannot parse \"%s\"", lineno, line);
        return -1;
oom:
        if (err) snprintf(err, errlen, "out of memory");
        return -1;
    }
    return 0;
}

static int emit(char *out, size_t outlen, size_t *used, const char *fmt, ...);
#include <stdarg.h>
static int emit(char *out, size_t outlen, size_t *used, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(out + *used, *used < outlen ? outlen - *used : 0, fmt, ap);
    va_end(ap);
    if (n < 0 || *used + (size_t)n >= outlen) return -1;
    *used += (size_t)n;
    return 0;
}

int bm_snapshot_write(const bm_snapshot_t *s, char *out, size_t outlen)
{
    size_t used = 0;
    if (outlen) out[0] = '\0';
    for (size_t i = 0; i < s->nprocs; i++)
        if (emit(out, outlen, &used, "P %d %s\n", s->procs[i].pid, s->procs[i].name)) return -1;
    for (size_t i = 0; i < s->nthreads; i++) {
        const bm_thread_t *t = &s->threads[i];
        char b[64];
        switch (t->block) {
        case BM_SEND: snprintf(b, sizeof b, "send:%d:%d", t->on_pid, t->on_id); break;
        case BM_REPLY: snprintf(b, sizeof b, "reply:%d:%d", t->on_pid, t->on_id); break;
        case BM_RECEIVE: snprintf(b, sizeof b, "recv:%d", t->on_id); break;
        case BM_JOIN: snprintf(b, sizeof b, "join:%d", t->on_id); break;
        case BM_MUTEX: snprintf(b, sizeof b, "mutex:%d:%d:%llx", t->on_pid, t->on_id, (unsigned long long)t->addr); break;
        default: snprintf(b, sizeof b, "-"); break;
        }
        if (emit(out, outlen, &used, "T %d %d %s %d %d %d %s%s%s\n", t->pid, t->tid, t->state, t->prio, t->real_prio,
                 t->last_chid, b, t->name[0] ? " " : "", t->name)) return -1;
    }
    return (int)used;
}
