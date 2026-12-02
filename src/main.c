/* blockmap: who is blocked on whom, live, on QNX 8.0.
 *
 *   blockmap                 one report of the running system (QNX only)
 *   blockmap -w SECS         repeat every SECS seconds (QNX only)
 *   blockmap -s              print the raw snapshot instead of the report (QNX only)
 *   blockmap -f FILE         analyse a saved snapshot (any host)
 *   blockmap -d              output Graphviz DOT instead of text
 *   blockmap -j              output JSON instead of text (for test rigs and CI)
 *   blockmap -w SECS -o DIR  flight recorder: watch quietly, and each time a new deadlock or
 *                            priority inversion appears, save the snapshot and the report in DIR
 *   blockmap -f FILE -o DIR  the same check, once, on a saved snapshot
 *
 * Exit status: 0 nothing wrong, 1 deadlock or priority inversion found, 2 error.
 * SPDX-License-Identifier: Apache-2.0 */
#include "model.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <time.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <errno.h>

#ifdef __QNXNTO__
int bm_collect(bm_snapshot_t *s, char *err, size_t errlen);   /* source_qnx.c */
int bm_owner_selfcheck(const char **why);                      /* source_qnx.c */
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

/* Terminal width when stdout is a terminal (COLUMNS wins), else 0: no wrapping in pipes and files. */
static int term_width(void)
{
    const char *c = getenv("COLUMNS");
    if (c && atoi(c) > 0) return atoi(c);
    struct winsize ws;
    if (isatty(STDOUT_FILENO) && ioctl(STDOUT_FILENO, TIOCGWINSZ, &ws) == 0 && ws.ws_col > 0) return ws.ws_col;
    return 0;
}

static bm_wait_key_t g_prev[4096];
static size_t g_nprev;
static int g_watch;     /* live view: redraw in place, so every line must clear its own tail */

/* Section headings in colour, on a terminal only, unless NO_COLOR is set (no-color.org). */
static void put_coloured(const char *text)
{
    static const struct { const char *head, *sgr; } H[] = {
        { "DEADLOCK", "1;31" }, { "PRIORITY INVERSION", "1;33" }, { "BOTTLENECK", "1;35" }, { "WAITING", "1" },
    };
    while (*text) {
        size_t len = strcspn(text, "\n");
        const char *sgr = NULL;
        for (size_t k = 0; k < sizeof H / sizeof H[0]; k++)
            if (strncmp(text, H[k].head, strlen(H[k].head)) == 0) sgr = H[k].sgr;
        if (sgr) printf("\033[%sm%.*s\033[0m", sgr, (int)len, text);
        else printf("%.*s", (int)len, text);
        text += len;
        if (*text == '\n') { fputs(g_watch ? "\033[K\n" : "\n", stdout); text++; }
    }
}

static void emit_text(const char *text)
{
    const char *nc = getenv("NO_COLOR");
    if ((isatty(STDOUT_FILENO) && !(nc && *nc)) || g_watch) put_coloured(text);
    else fputs(text, stdout);
}

/* Terminal height, for the live view (LINES wins). 0 when unknown. */
static int term_height(void)
{
    const char *l = getenv("LINES");
    if (l && atoi(l) > 0) return atoi(l);
    struct winsize ws;
    if (isatty(STDOUT_FILENO) && ioctl(STDOUT_FILENO, TIOCGWINSZ, &ws) == 0 && ws.ws_row > 0) return ws.ws_row;
    return 0;
}

/* Live view: keep the report on one screen (the header line is already printed). */
static void fit_height(char *text, int rows)
{
    if (rows < 6) return;
    int keep = rows - 4, lines = 0;     /* header, the "more" line, and the prompt that follows Ctrl-C */
    for (char *p = text; *p; p++) {
        if (*p != '\n') continue;
        if (++lines == keep) {
            int more = 0;
            for (char *q = p + 1; *q; q++) more += *q == '\n';
            if (more > 0) sprintf(p + 1, "  ... %d more lines (make the window taller, or run blockmap without -w)\n", more);
            return;
        }
    }
}

static int report(const bm_snapshot_t *s, int dot, int raw, int json)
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
    if (g_watch) {
        if (g_nprev) bm_mark_fresh(s, &a, g_prev, g_nprev);   /* nothing is NEW on the first screen */
        g_nprev = bm_wait_keys(s, &a, g_prev, sizeof g_prev / sizeof g_prev[0]);
    }
    int n = json ? bm_render_json(s, &a, out, outlen) : dot ? bm_render_dot(s, &a, out, outlen) : bm_render_text(s, &a, out, outlen);
    int width = (dot || json) ? 0 : term_width();
    if (width > 1) width -= 1;          /* a line that exactly fills the screen makes some terminals wrap early */
    char *wrapped = (n >= 0 && width > 0) ? malloc(outlen * 2) : NULL;
    if (wrapped && bm_wrap(out, width, wrapped, outlen * 2) >= 0) { if (g_watch) fit_height(wrapped, term_height()); emit_text(wrapped); }
    else if (n >= 0) { if (dot || json) fputs(out, stdout); else emit_text(out); }
    free(wrapped);
    int rc = n < 0 ? 2 : (a.deadlocked_threads || a.inversions) ? 1 : 0;
    bm_analysis_free(&a);
    free(out);
    return rc;
}

/* Which threads are in trouble: a fingerprint, so one incident is saved once, not every cycle. */
static unsigned long incident_id(const bm_snapshot_t *s, const bm_analysis_t *a)
{
    unsigned long h = 1469598103u;
    int any = 0;
    for (size_t i = 0; i < a->n; i++) {
        if (!a->nodes[i].deadlocked && a->nodes[i].inversion_holder < 0) continue;
        any = 1;
        h = (h ^ (unsigned long)s->threads[i].pid) * 16777619u;
        h = (h ^ (unsigned long)s->threads[i].tid) * 16777619u;
    }
    return any ? (h ? h : 1) : 0;
}

/* Flight recorder: on a new incident, write DIR/blockmap-<time>.snap and .txt. Returns 1 if saved. */
static int record_incident(const bm_snapshot_t *s, const char *dir, unsigned long *last)
{
    bm_analysis_t a;
    if (bm_analyse(s, &a) != 0) return -1;
    unsigned long id = incident_id(s, &a);
    int saved = 0;
    if (id && id != *last) {
        char stamp[32], path[512];
        time_t now = time(NULL);
        strftime(stamp, sizeof stamp, "%Y%m%d-%H%M%S", localtime(&now));
        size_t len = 4096 + s->nthreads * 512;
        char *buf = malloc(len);
        if (buf) {
            const char *ext[2] = { "snap", "txt" };
            for (int k = 0; k < 2; k++) {
                int n = k == 0 ? bm_snapshot_write(s, buf, len) : bm_render_text(s, &a, buf, len);
                snprintf(path, sizeof path, "%s/blockmap-%s.%s", dir, stamp, ext[k]);
                FILE *f = n >= 0 ? fopen(path, "w") : NULL;
                if (f) { fputs(buf, f); fclose(f); saved = 1; }
                else fprintf(stderr, "blockmap: cannot write %s\n", path);
            }
            free(buf);
        }
        if (saved) {
            char when[32];
            strftime(when, sizeof when, "%Y-%m-%d %H:%M:%S", localtime(&now));
            printf("%s  deadlocked threads %d, priority inversions %d  saved %s/blockmap-%s.snap and .txt\n",
                   when, a.deadlocked_threads, a.inversions, dir, stamp);
            fflush(stdout);
        }
    }
    *last = id;
    bm_analysis_free(&a);
    return saved;
}

/* The flight recorder's folder: created (with parents) if missing, and proved writable before
 * watching starts, so a hang days later is never lost to a typo or a missing /data/hangs. */
static int prepare_outdir(const char *dir)
{
    char path[512];
    size_t len = strlen(dir);
    if (len == 0 || len >= sizeof path - 32) { fprintf(stderr, "blockmap: -o needs a folder name\n"); return -1; }
    memcpy(path, dir, len + 1);
    for (char *p = path + 1; ; p++) {
        if (*p == '/' || *p == '\0') {
            char was = *p;
            *p = '\0';
            struct stat st;
            /* An existing folder is fine even where mkdir fails for another reason (read-only /proc). */
            if (mkdir(path, 0755) != 0 && !(stat(path, &st) == 0 && S_ISDIR(st.st_mode))) {
                fprintf(stderr, "blockmap: cannot create %s: %s\n", path, strerror(errno));
                return -1;
            }
            *p = was;
            if (was == '\0') break;
        }
    }
    snprintf(path, sizeof path, "%s/.blockmap-write-test", dir);
    FILE *f = fopen(path, "w");
    if (!f) { fprintf(stderr, "blockmap: cannot write in %s: %s\n", dir, strerror(errno)); return -1; }
    fclose(f);
    remove(path);
    return 0;
}

int main(int argc, char **argv)
{
    const char *file = NULL, *outdir = NULL;
    int dot = 0, raw = 0, json = 0, watch = 0, c;
    unsigned long last_incident = 0;
    char err[160] = "";
    while ((c = getopt(argc, argv, "f:dsjw:o:ch")) != -1) {
        switch (c) {
        case 'f': file = optarg; break;
        case 'd': dot = 1; break;
        case 'j': json = 1; break;
        case 's': raw = 1; break;
        case 'w': watch = atoi(optarg); break;
        case 'o': outdir = optarg; break;
        case 'c': {
#ifdef __QNXNTO__
            /* Self-check of the undocumented mutex-owner decoding on this system. */
            const char *why;
            int r = bm_owner_selfcheck(&why);
            printf("mutex owner decoding: %s (%s)\n", r == 1 ? "verified" : r == 0 ? "NOT recognised, owners will not be shown" : "not checked", why);
            return r == 1 ? 0 : 1;
#else
            puts("mutex owner decoding: only checked on QNX");
            return 1;
#endif
        }
        default:
            fprintf(stderr, "usage: blockmap [-f snapshot] [-d | -j | -s] [-w seconds] [-o dir] [-c]\n");
            return c == 'h' ? 0 : 2;
        }
    }
    if (outdir && prepare_outdir(outdir) != 0) return 2;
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
        int rc = outdir ? record_incident(&s, outdir, &last_incident) : report(&s, dot, raw, json);
        bm_snapshot_free(&s);
        return rc < 0 ? 2 : rc;
    }
#ifdef __QNXNTO__
    if (watch > 0 && !outdir && !dot && !json && !raw) fputs("\033[2J", stdout);
    for (;;) {
        bm_snapshot_init(&s);
        if (bm_collect(&s, err, sizeof err) != 0) { fprintf(stderr, "blockmap: %s\n", err); bm_snapshot_free(&s); return 2; }
        int rc;
        if (outdir) {
            rc = record_incident(&s, outdir, &last_incident);       /* quiet: one line per new incident */
        } else {
            if (watch > 0 && !dot && !json && !raw) {
                char now[16];
                time_t t = time(NULL);
                strftime(now, sizeof now, "%H:%M:%S", localtime(&t));
                g_watch = 1;
                /* Home the cursor and redraw in place, then clear what is left: no flicker. */
                printf("\033[H\033[7m blockmap  %s  refresh %d s  Ctrl-C to stop \033[0m\033[K\n", now, watch);
            }
            rc = report(&s, dot, raw, json);
            if (watch > 0 && !dot && !json && !raw) fputs("\033[J", stdout);
        }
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
