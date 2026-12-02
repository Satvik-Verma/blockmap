/* Host tests for the portable part of blockmap. Build and run with `make test`.
 * SPDX-License-Identifier: Apache-2.0 */
#include "../src/model.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failures, checks;
#define CHECK(cond) do { checks++; if (!(cond)) { failures++; printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond); } } while (0)

static char *slurp(const char *name)
{
    char path[256];
    snprintf(path, sizeof path, "tests/snapshots/%s", name);
    FILE *f = fopen(path, "r");
    if (!f) { printf("cannot open %s\n", path); exit(2); }
    char *buf = calloc(1, 1 << 16);
    size_t n = fread(buf, 1, (1 << 16) - 1, f);
    buf[n] = '\0';
    fclose(f);
    return buf;
}

static void load(const char *name, bm_snapshot_t *s, bm_analysis_t *a)
{
    char err[160] = "";
    char *text = slurp(name);
    bm_snapshot_init(s);
    if (bm_snapshot_parse(s, text, err, sizeof err) != 0) { printf("%s: %s\n", name, err); exit(2); }
    free(text);
    if (bm_analyse(s, a) != 0) exit(2);
}

static int idx(const bm_snapshot_t *s, int pid, int tid)
{
    for (size_t i = 0; i < s->nthreads; i++)
        if (s->threads[i].pid == pid && s->threads[i].tid == tid) return (int)i;
    printf("no thread %d-%d\n", pid, tid);
    exit(2);
}

static void done(bm_snapshot_t *s, bm_analysis_t *a) { bm_analysis_free(a); bm_snapshot_free(s); }

static void test_clean(void)
{
    bm_snapshot_t s; bm_analysis_t a;
    load("clean.snap", &s, &a);
    CHECK(s.nprocs == 3 && s.nthreads == 5);
    CHECK(a.deadlocked_threads == 0 && a.inversions == 0);
    /* The client waits on the busy worker, never on the idle receive-blocked one. */
    const bm_node_t *c = &a.nodes[idx(&s, 200, 1)];
    CHECK(c->ncand == 1 && c->cand[0] == idx(&s, 100, 2) && c->certain);
    CHECK(strcmp(s.threads[idx(&s, 100, 1)].name, "pool-1") == 0);
    CHECK(s.threads[idx(&s, 200, 1)].name[0] == '\0');
    done(&s, &a);
}

static void test_deadlock2(void)
{
    bm_snapshot_t s; bm_analysis_t a; char out[4096];
    load("deadlock2.snap", &s, &a);
    /* navd and mapd form the cycle; the hmi ui thread waits on navd and is dragged in. */
    CHECK(a.deadlocked_threads == 3);
    CHECK(a.nodes[idx(&s, 300, 1)].deadlock_certain);
    CHECK(a.nodes[idx(&s, 400, 1)].deadlock_certain);
    CHECK(a.nodes[idx(&s, 500, 1)].deadlocked && a.nodes[idx(&s, 500, 1)].deadlock_certain);
    CHECK(!a.nodes[idx(&s, 500, 2)].deadlocked);
    CHECK(a.inversions == 0);                    /* inside a deadlock the cycle is the finding */
    /* Waiters are counted once each, even when the chain runs round a cycle. */
    CHECK(a.nodes[idx(&s, 300, 1)].chain_len == 2);        /* mapd and hmi */
    CHECK(a.nodes[idx(&s, 400, 1)].chain_len == 2);        /* navd and, through it, hmi */
    CHECK(a.nodes[idx(&s, 500, 1)].chain_len == 0);
    CHECK(bm_render_text(&s, &a, out, sizeof out) > 0);
    CHECK(strstr(out, "DEADLOCK: 3 threads") != NULL);
    CHECK(strstr(out, "navd/main (300-1)") != NULL);
    CHECK(bm_render_dot(&s, &a, out, sizeof out) > 0);
    CHECK(strstr(out, "color=red") != NULL && strstr(out, "t0 -> t1") != NULL);
    done(&s, &a);
}

static void test_deadlock3(void)
{
    bm_snapshot_t s; bm_analysis_t a;
    load("deadlock3.snap", &s, &a);
    CHECK(a.deadlocked_threads == 4);
    CHECK(!a.nodes[idx(&s, 700, 2)].deadlocked);            /* idle in MsgReceive: not part of it */
    CHECK(a.nodes[idx(&s, 600, 3)].ncand == 1 && a.nodes[idx(&s, 600, 3)].cand[0] == idx(&s, 700, 1));
    done(&s, &a);
}

static void test_inversion(void)
{
    bm_snapshot_t s; bm_analysis_t a; char out[4096];
    load("inversion.snap", &s, &a);
    CHECK(a.deadlocked_threads == 0);
    CHECK(a.inversions == 1);                    /* gateway (10) behind store (10) is not an inversion */
    CHECK(a.nodes[idx(&s, 800, 1)].inversion_holder == idx(&s, 1000, 1));
    CHECK(a.nodes[idx(&s, 1000, 1)].chain_len == 2);
    CHECK(a.nodes[idx(&s, 900, 1)].chain_len == 1);
    CHECK(bm_render_text(&s, &a, out, sizeof out) > 0);
    CHECK(strstr(out, "control/loop (800-1) at prio 50 is stuck behind store/main (1000-1), ready to run at prio 10") != NULL);
    CHECK(strstr(out, "BOTTLENECK: 2 threads are waiting behind store/main") != NULL);
    done(&s, &a);

    load("inherit-ok.snap", &s, &a);
    CHECK(a.inversions == 0 && a.deadlocked_threads == 0);
    done(&s, &a);
}

static void test_ambiguous(void)
{
    bm_snapshot_t s; bm_analysis_t a; char out[4096];
    load("ambiguous.snap", &s, &a);
    /* w1 waits on the client, so it cannot be the replier: only w2 is left, and it is running. */
    CHECK(a.nodes[idx(&s, 10, 1)].ncand == 1 && a.nodes[idx(&s, 10, 1)].cand[0] == idx(&s, 20, 2));
    CHECK(a.deadlocked_threads == 0);
    done(&s, &a);

    /* Two possible repliers, neither waiting on the client: drawn dashed. */
    {
        char err[160];
        bm_snapshot_init(&s);
        CHECK(bm_snapshot_parse(&s, "P 10 c\nP 20 srv\nT 10 1 REPLY 10 10 -1 reply:20:1\n"
                                    "T 20 1 RUNNING 10 10 -1 -\nT 20 2 NANOSLEEP 10 10 -1 -\n", err, sizeof err) == 0);
        CHECK(bm_analyse(&s, &a) == 0);
        CHECK(a.nodes[0].ncand == 2 && !a.nodes[0].certain && a.deadlocked_threads == 0);
        CHECK(bm_render_dot(&s, &a, out, sizeof out) > 0 && strstr(out, "style=dashed") != NULL);
        done(&s, &a);
    }

    load("ambiguous-stuck.snap", &s, &a);
    CHECK(a.deadlocked_threads == 3);
    CHECK(!a.nodes[idx(&s, 10, 1)].deadlock_certain);      /* which server thread: inferred */
    CHECK(!a.nodes[idx(&s, 20, 1)].deadlock_certain);      /* leans on an inferred member */
    CHECK(bm_render_text(&s, &a, out, sizeof out) > 0 && strstr(out, "[server thread inferred]") != NULL);
    done(&s, &a);
}

static void test_qnx_shapes(void)
{
    /* Shapes seen on a real QNX 8.0 system: a shell parked on a serial driver whose threads are
     * idle or interrupt threads, and blocked times. */
    bm_snapshot_t s; bm_analysis_t a; char out[4096], err[160];
    bm_snapshot_init(&s);
    CHECK(bm_snapshot_parse(&s,
        "P 45060 devc-ser8250\nP 57351 ksh\n"
        "T 45060 1 RECEIVE 10 10 -1 recv:1\nT 45060 2 INTR 254 254 -1 -\nT 45060 3 INTR 254 254 -1 -\n"
        "T 57351 1 REPLY 10 10 61234 reply:45060:1\n", err, sizeof err) == 0);
    CHECK(bm_analyse(&s, &a) == 0);
    CHECK(a.nodes[3].ncand == 0 && a.deadlocked_threads == 0);
    CHECK(bm_render_text(&s, &a, out, sizeof out) > 0);
    CHECK(strstr(out, "ksh (57351-1) prio 10  waiting for a reply from devc-ser8250 (45060): request held by the server, no thread working on it  for 61.2 s") != NULL);
    CHECK(strstr(out, "1 waiting on another thread or server") != NULL);
    done(&s, &a);
}

static void test_inversion_same_process(void)
{
    /* As captured from demos/demo_inversion.c: the server is in the client's process, so the
     * kernel only says "process 7"; main joins control, so it cannot be the replier. */
    bm_snapshot_t s; bm_analysis_t a; char out[4096], err[160];
    const char *base =
        "P 7 demo_inversion\n"
        "T 7 1 JOIN 10 10 2000 join:3 main\n"
        "T 7 3 REPLY 50 50 2000 reply:7:1 control\n";
    char text[512];
    snprintf(text, sizeof text, "%sT 7 2 READY 10 10 0 - server\nT 7 4 RUNNING 30 30 0 - logger\n", base);
    bm_snapshot_init(&s);
    CHECK(bm_snapshot_parse(&s, text, err, sizeof err) == 0);
    CHECK(bm_analyse(&s, &a) == 0);
    CHECK(a.nodes[1].ncand == 2);                                   /* main dropped: it waits on control */
    CHECK(a.inversions == 1 && a.nodes[1].inversion_holder == 2);
    CHECK(bm_render_text(&s, &a, out, sizeof out) > 0);
    CHECK(strstr(out, "demo_inversion/control (7-3) at prio 50 is stuck behind demo_inversion/server (7-2), ready to run at prio 10  [server thread inferred]") != NULL);
    done(&s, &a);

    /* Seen on a real run: blockmap itself is running, so server (10) and logger (30) are both
     * READY. The starved thread is the server, whichever order the threads are listed in. */
    snprintf(text, sizeof text, "%sT 7 2 READY 10 10 0 - server\nT 7 4 READY 30 30 0 - logger\n", base);
    bm_snapshot_init(&s);
    CHECK(bm_snapshot_parse(&s, text, err, sizeof err) == 0);
    CHECK(bm_analyse(&s, &a) == 0);
    CHECK(a.inversions == 1 && a.nodes[1].inversion_holder == 2);
    done(&s, &a);
    snprintf(text, sizeof text, "P 7 d\nT 7 4 READY 30 30 0 - logger\nT 7 2 READY 10 10 0 - server\nT 7 3 REPLY 50 50 2000 reply:7:1 control\n");
    bm_snapshot_init(&s);
    CHECK(bm_snapshot_parse(&s, text, err, sizeof err) == 0);
    CHECK(bm_analyse(&s, &a) == 0);
    CHECK(a.inversions == 1 && a.nodes[2].inversion_holder == 1);
    done(&s, &a);

    /* Inheritance working: the server runs boosted at 50. Nothing to report. */
    snprintf(text, sizeof text, "%sT 7 2 RUNNING 50 10 0 - server\nT 7 4 READY 30 30 0 - logger\n", base);
    bm_snapshot_init(&s);
    CHECK(bm_snapshot_parse(&s, text, err, sizeof err) == 0);
    CHECK(bm_analyse(&s, &a) == 0);
    CHECK(a.inversions == 0);
    done(&s, &a);

    /* Lower-priority repliers that are all blocked (none READY): not reported. */
    snprintf(text, sizeof text, "%sT 7 2 NANOSLEEP 10 10 0 - server\nT 7 4 SEM 30 30 0 - logger\n", base);
    bm_snapshot_init(&s);
    CHECK(bm_snapshot_parse(&s, text, err, sizeof err) == 0);
    CHECK(bm_analyse(&s, &a) == 0);
    CHECK(a.inversions == 0);
    done(&s, &a);
}

static void test_wrap(void)
{
    char out[512];
    CHECK(bm_wrap("short\n", 80, out, sizeof out) > 0 && strcmp(out, "short\n") == 0);
    CHECK(bm_wrap("aaaa bbbb cccc dddd eeee ffff gggg hhhh iiii jjjj kkkk llll mmmm\nend", 40, out, sizeof out) > 0);
    CHECK(strcmp(out, "aaaa bbbb cccc dddd eeee ffff gggg hhhh\n      iiii jjjj kkkk llll mmmm\nend") == 0);
    CHECK(bm_wrap("xxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxx", 40, out, sizeof out) > 0);
    CHECK(strncmp(out, "xxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxx\n      xxxxxxxxxx", 57) == 0);   /* no space: hard cut */
    CHECK(bm_wrap("abc def", 80, out, 4) == -1);                                                  /* too small: reported */
}

static void test_fresh(void)
{
    bm_snapshot_t s; bm_analysis_t a; char out[4096];
    bm_wait_key_t prev[64];
    load("bottleneck-like.snap", &s, &a);
    size_t n = bm_wait_keys(&s, &a, prev, 64);
    CHECK(n == 3);
    bm_analysis_free(&a); bm_snapshot_free(&s);
    /* Next refresh: one more client queued, the others unchanged. */
    char err[160];
    bm_snapshot_init(&s);
    CHECK(bm_snapshot_parse(&s, "P 1 srv\nP 2 cli\nT 1 1 NANOSLEEP 10 10 900 - worker\n"
        "T 2 1 REPLY 10 10 3000 reply:1:1 c1\nT 2 2 SEND 10 10 2000 send:1:1 c2\nT 2 3 SEND 10 10 1000 send:1:1 c3\n"
        "T 2 4 SEND 10 10 100 send:1:1 c4\n", err, sizeof err) == 0);
    CHECK(bm_analyse(&s, &a) == 0);
    bm_mark_fresh(&s, &a, prev, n);
    CHECK(!a.nodes[1].fresh && !a.nodes[2].fresh && !a.nodes[3].fresh && a.nodes[4].fresh);
    CHECK(bm_render_text(&s, &a, out, sizeof out) > 0);
    CHECK(strstr(out, "cli/c4 (2-4) prio 10  sent, not yet received by srv/worker (1-1)  for 0.1 s  NEW") != NULL);
    /* Longest-blocked first in WAITING. */
    CHECK(strstr(out, "cli/c1") < strstr(out, "cli/c2") && strstr(out, "cli/c3") < strstr(out, "cli/c4"));
    done(&s, &a);
}

static void test_bottleneck_in_deadlock(void)
{
    bm_snapshot_t s; bm_analysis_t a; char out[8192], err[160];
    /* A mutex cycle, with main joining one of the pair: the busiest thread is in the deadlock. */
    bm_snapshot_init(&s);
    CHECK(bm_snapshot_parse(&s, "P 5 demo\nT 5 1 JOIN 10 10 1000 join:2 main\n"
        "T 5 2 MUTEX 10 10 900 mutex:5:3:10 writer\nT 5 3 MUTEX 10 10 900 mutex:5:2:18 reader\n", err, sizeof err) == 0);
    CHECK(bm_analyse(&s, &a) == 0);
    CHECK(bm_render_text(&s, &a, out, sizeof out) > 0);
    CHECK(strstr(out, "waiting for a mutex held by demo/reader (5-3)  for 0.9 s") != NULL);
    CHECK(strstr(out, "(itself in the deadlock above)") != NULL);
    CHECK(bm_render_json(&s, &a, out, sizeof out) > 0);
    CHECK(strstr(out, "\"deadlocked\":true,\"thread\"") != NULL);
    done(&s, &a);
}

static void test_two_deadlocks(void)
{
    /* A message cycle in one pair of servers and a mutex cycle in another process, with main
     * joining one of that pair: two deadlocks that share nothing, reported apart. */
    bm_snapshot_t s; bm_analysis_t a; char err[128], out[4096];
    bm_snapshot_init(&s);
    CHECK(bm_snapshot_parse(&s, "P 300 navd\nP 400 mapd\nP 5 demo\n"
        "T 300 1 REPLY 20 20 1 reply:400:1 main\nT 400 1 SEND 20 20 1 send:300:1 main\n"
        "T 5 1 JOIN 10 10 900 join:2 main\nT 5 2 MUTEX 10 10 900 mutex:5:3:10 writer\nT 5 3 MUTEX 10 10 900 mutex:5:2:18 reader\n"
        "T 5 4 RUNNING 10 10 -1 - idle\n", err, sizeof err) == 0);
    CHECK(bm_analyse(&s, &a) == 0);
    CHECK(a.deadlocked_threads == 5 && a.deadlocks == 2);
    CHECK(a.nodes[idx(&s, 300, 1)].deadlock_group == 1 && a.nodes[idx(&s, 400, 1)].deadlock_group == 1);
    CHECK(a.nodes[idx(&s, 5, 1)].deadlock_group == 2 && a.nodes[idx(&s, 5, 2)].deadlock_group == 2 && a.nodes[idx(&s, 5, 3)].deadlock_group == 2);
    CHECK(a.nodes[idx(&s, 5, 4)].deadlock_group == 0);
    bm_render_text(&s, &a, out, sizeof out);
    CHECK(strstr(out, "DEADLOCK: 5 threads can never run again, in 2 separate deadlocks") != NULL);
    CHECK(strstr(out, " deadlock 1 of 2: 2 threads\n  navd/main") != NULL);
    CHECK(strstr(out, " deadlock 2 of 2: 3 threads\n  demo/main") != NULL);
    bm_render_json(&s, &a, out, sizeof out);
    CHECK(strstr(out, "\"deadlocks\":2") != NULL && strstr(out, "\"deadlock_group\":2") != NULL);
    bm_analysis_free(&a); bm_snapshot_free(&s);
    /* One deadlock keeps the plain heading. */
    load("deadlock2.snap", &s, &a);
    bm_render_text(&s, &a, out, sizeof out);
    CHECK(a.deadlocks == 1 && strstr(out, "DEADLOCK: 3 threads can never run again\n") != NULL && strstr(out, "deadlock 1 of") == NULL);
    bm_analysis_free(&a); bm_snapshot_free(&s);
}

static void test_format(void)
{
    bm_snapshot_t s, s2; bm_analysis_t a; char out[8192], err[160];
    load("deadlock3.snap", &s, &a);
    int n = bm_snapshot_write(&s, out, sizeof out);
    CHECK(n > 0);
    bm_snapshot_init(&s2);
    CHECK(bm_snapshot_parse(&s2, out, err, sizeof err) == 0);
    CHECK(s2.nthreads == s.nthreads && s2.nprocs == s.nprocs);
    CHECK(memcmp(s2.threads, s.threads, s.nthreads * sizeof *s.threads) == 0);
    CHECK(s2.threads[0].addr == 0x1f00);
    bm_snapshot_free(&s2);
    CHECK(bm_snapshot_write(&s, out, 10) == -1);           /* too small: reported, not overrun */
    done(&s, &a);

    bm_snapshot_init(&s);
    CHECK(bm_snapshot_parse(&s, "T 1 1 READY 10 10 -1 bogus:1\n", err, sizeof err) == -1);
    CHECK(strstr(err, "line 1") != NULL && s.nthreads == 0);
    bm_snapshot_free(&s);
    bm_snapshot_init(&s);
    CHECK(bm_snapshot_parse(&s, "hello\n", err, sizeof err) == -1);
    CHECK(bm_snapshot_parse(&s, "", err, sizeof err) == 0);
    CHECK(bm_analyse(&s, &a) == 0 && a.n == 0);            /* empty system */
    CHECK(bm_render_text(&s, &a, out, sizeof out) > 0);
    done(&s, &a);

    /* A thread joining itself or a missing thread gets no edge. */
    bm_snapshot_init(&s);
    CHECK(bm_snapshot_parse(&s, "P 5 x\nT 5 1 JOIN 10 10 -1 join:1\nT 5 2 JOIN 10 10 -1 join:9\nT 5 3 MUTEX 10 10 -1 mutex:0:0:abc\n", err, sizeof err) == 0);
    CHECK(bm_analyse(&s, &a) == 0);
    CHECK(a.nodes[0].ncand == 0 && a.nodes[1].ncand == 0 && a.nodes[2].ncand == 0 && a.deadlocked_threads == 0);
    done(&s, &a);
}

int main(void)
{
    test_clean();
    test_deadlock2();
    test_deadlock3();
    test_inversion();
    test_ambiguous();
    test_qnx_shapes();
    test_inversion_same_process();
    test_wrap();
    test_fresh();
    test_bottleneck_in_deadlock();
    test_two_deadlocks();
    test_format();
    printf("%d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
