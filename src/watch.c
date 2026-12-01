/* blockmap: watch-mode bookkeeping. Which waits are new since the previous refresh.
 * SPDX-License-Identifier: Apache-2.0 */
#include "model.h"

static int is_wait(const bm_thread_t *t, const bm_node_t *n)
{
    return n->ncand > 0 || t->block == BM_SEND || t->block == BM_REPLY;
}

size_t bm_wait_keys(const bm_snapshot_t *s, const bm_analysis_t *a, bm_wait_key_t *keys, size_t max)
{
    size_t k = 0;
    for (size_t i = 0; i < a->n && k < max; i++) {
        const bm_thread_t *t = &s->threads[i];
        if (!is_wait(t, &a->nodes[i])) continue;
        keys[k].pid = t->pid; keys[k].tid = t->tid; keys[k].on_pid = t->on_pid; keys[k].on_id = t->on_id; keys[k].block = (int)t->block;
        k++;
    }
    return k;
}

void bm_mark_fresh(const bm_snapshot_t *s, bm_analysis_t *a, const bm_wait_key_t *prev, size_t nprev)
{
    for (size_t i = 0; i < a->n; i++) {
        const bm_thread_t *t = &s->threads[i];
        a->nodes[i].fresh = 0;
        if (!is_wait(t, &a->nodes[i])) continue;
        int seen = 0;
        for (size_t k = 0; k < nprev && !seen; k++)
            seen = prev[k].pid == t->pid && prev[k].tid == t->tid && prev[k].block == (int)t->block &&
                   prev[k].on_pid == t->on_pid && prev[k].on_id == t->on_id;
        a->nodes[i].fresh = !seen;
    }
}
