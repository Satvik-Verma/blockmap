/* blockmap: who is blocked on whom, live, on QNX 8.0.
 *
 *   blockmap                 one report of the running system (QNX only)
 *   blockmap -w SECS         repeat every SECS seconds (QNX only)
 *   blockmap -s              print the raw snapshot instead of the report (QNX only)
 *   blockmap -f FILE         analyse a saved snapshot (any host)
 *   blockmap -d              output Graphviz DOT instead of text
 *
 * Exit status: 0 nothing wrong, 1 deadlock or priority inversion found, 2 error.
 * SPDX-License-Identifier: Apache-2.0 */
#include "model.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#ifdef __QNXNTO__
int bm_collect(bm_snapshot_t *s, char *err, size_t errlen);   /* source_qnx.c */
#endif

static char *slurp(const char *path)
{
    FILE *f = strcmp(path, "-") == 0 ? stdin : fopen(path, "r");
    if (!f) return NULL;
    size_t cap = 1 << 16, len = 0;
    char *buf = malloc(cap);
    while (buf) {
        len += fread(buf + len, 1, cap - len - 1, f);
        if (len < cap - 1) break;
        char *n = realloc(buf, cap *= 2);
        if (!n) { free(buf); buf = NULL; }
        else buf = n;
    }
    if (f != stdin) fclose(f);
    if (buf) buf[len] = '\0';
    return buf;
}

static int report(const bm_snapshot_t *s, int dot, int raw)
{
    size_t outlen = 4096 + s->nthreads * 512;
    char *out = malloc(outlen);
    bm_analysis_t a;
    if (!out) return 2;
    if (raw) {
        int n = bm_snapshot_write(s, out, outlen);
        if (n >= 0) fputs(out, stdout);
        free(out);
        return n < 0 ? 2 : 0;
    }
    if (bm_analyse(s, &a) != 0) { free(out); return 2; }
    int n = dot ? bm_render_dot(s, &a, out, outlen) : bm_render_text(s, &a, out, outlen);
    if (n >= 0) fputs(out, stdout);
    int rc = n < 0 ? 2 : (a.deadlocked_threads || a.inversions) ? 1 : 0;
    bm_analysis_free(&a);
    free(out);
    return rc;
}

int main(int argc, char **argv)
{
    const char *file = NULL;
    int dot = 0, raw = 0, watch = 0, c;
    char err[160] = "";
    while ((c = getopt(argc, argv, "f:dsw:h")) != -1) {
        switch (c) {
        case 'f': file = optarg; break;
        case 'd': dot = 1; break;
        case 's': raw = 1; break;
        case 'w': watch = atoi(optarg); break;
        default:
            fprintf(stderr, "usage: blockmap [-f snapshot] [-d] [-s] [-w seconds]\n");
            return c == 'h' ? 0 : 2;
        }
    }
    bm_snapshot_t s;
    if (file) {
        char *text = slurp(file);
        if (!text) { fprintf(stderr, "blockmap: cannot read %s\n", file); return 2; }
        bm_snapshot_init(&s);
        if (bm_snapshot_parse(&s, text, err, sizeof err) != 0) {
            fprintf(stderr, "blockmap: %s\n", err);
            free(text);
            bm_snapshot_free(&s);
            return 2;
        }
        free(text);
        int rc = report(&s, dot, raw);
        bm_snapshot_free(&s);
        return rc;
    }
#ifdef __QNXNTO__
    for (;;) {
        bm_snapshot_init(&s);
        if (bm_collect(&s, err, sizeof err) != 0) { fprintf(stderr, "blockmap: %s\n", err); bm_snapshot_free(&s); return 2; }
        if (watch > 0) fputs("\033[H\033[2J", stdout);
        int rc = report(&s, dot, raw);
        bm_snapshot_free(&s);
        if (watch <= 0) return rc;
        fflush(stdout);
        sleep((unsigned)watch);
    }
#else
    (void)watch;
    fprintf(stderr, "blockmap: live collection needs QNX; on this host use -f <snapshot>\n");
    return 2;
#endif
}
