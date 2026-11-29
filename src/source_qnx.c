/* blockmap: live collector for QNX 8.0, reading /proc/<pid>/ctl with devctl().
 *
 * STATUS: DRAFT, NEVER COMPILED. Written from the public QNX 8.0 documentation
 * ("Controlling processes via the /proc filesystem", DCMD_PROC_TIDSTATUS, "Thread
 * information") before the SDP was available. To verify on the first QNX build:
 *   - field names inside debug_thread_t's `blocked` union (join.tid in particular)
 *   - that reading other users' processes works with the abilities blockmap is run with
 *   - how to read a mutex owner (not documented; BM_MUTEX is reported with owner unknown)
 * SPDX-License-Identifier: Apache-2.0 */
#ifdef __QNXNTO__
#include "model.h"

#include <devctl.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/neutrino.h>
#include <sys/procfs.h>
#include <sys/states.h>

static const char *state_name(int st)
{
    switch (st) {
    case STATE_DEAD: return "DEAD";
    case STATE_RUNNING: return "RUNNING";
    case STATE_READY: return "READY";
    case STATE_STOPPED: return "STOPPED";
    case STATE_SEND: return "SEND";
    case STATE_RECEIVE: return "RECEIVE";
    case STATE_REPLY: return "REPLY";
    case STATE_SIGSUSPEND: return "SIGSUSPEND";
    case STATE_SIGWAITINFO: return "SIGWAITINFO";
    case STATE_NANOSLEEP: return "NANOSLEEP";
    case STATE_MUTEX: return "MUTEX";
    case STATE_CONDVAR: return "CONDVAR";
    case STATE_JOIN: return "JOIN";
    case STATE_INTR: return "INTR";
    case STATE_SEM: return "SEM";
    default: return "OTHER";
    }
}

static void proc_name(int pid, char *out, size_t len)
{
    char path[64], buf[256];
    snprintf(path, sizeof path, "/proc/%d/exefile", pid);
    int fd = open(path, O_RDONLY);
    ssize_t n = fd >= 0 ? read(fd, buf, sizeof buf - 1) : -1;
    if (fd >= 0) close(fd);
    if (n <= 0) { snprintf(out, len, "pid%d", pid); return; }
    buf[n] = '\0';
    const char *base = strrchr(buf, '/');
    snprintf(out, len, "%s", base ? base + 1 : buf);
}

static int collect_process(bm_snapshot_t *s, int pid)
{
    char path[64], name[BM_NAME_MAX];
    snprintf(path, sizeof path, "/proc/%d/ctl", pid);
    int fd = open(path, O_RDONLY);
    if (fd < 0) return 0;                      /* gone, or not ours to read: skip, not an error */
    proc_name(pid, name, sizeof name);
    if (!bm_add_proc(s, pid, name)) { close(fd); return -1; }

    procfs_status st;
    for (int tid = 1;; tid = st.tid + 1) {
        memset(&st, 0, sizeof st);
        st.tid = tid;
        /* Returns the thread with this tid, or the next higher one; fails when none is left. */
        if (devctl(fd, DCMD_PROC_TIDSTATUS, &st, sizeof st, NULL) != EOK) break;
        bm_thread_t *t = bm_add_thread(s);
        if (!t) { close(fd); return -1; }
        t->pid = pid;
        t->tid = st.tid;
        t->prio = st.priority;
        t->real_prio = st.real_priority;
        t->last_chid = st.last_chid;
        snprintf(t->state, sizeof t->state, "%s", state_name(st.state));
        switch (st.state) {
        case STATE_SEND:
        case STATE_REPLY:
            t->block = st.state == STATE_SEND ? BM_SEND : BM_REPLY;
            t->on_pid = st.blocked.connect.pid;
            t->on_id = st.blocked.connect.chid;
            break;
        case STATE_RECEIVE:
            t->block = BM_RECEIVE;
            t->on_id = st.blocked.channel.chid;
            break;
        case STATE_JOIN:
            t->block = BM_JOIN;
            t->on_id = st.blocked.join.tid;
            break;
        case STATE_MUTEX:
            t->block = BM_MUTEX;                /* owner not available from this call */
            t->addr = (uint64_t)st.blocked.sync.id;
            break;
        default:
            break;
        }
    }
    close(fd);
    return 0;
}

int bm_collect(bm_snapshot_t *s, char *err, size_t errlen)
{
    DIR *d = opendir("/proc");
    if (!d) { snprintf(err, errlen, "cannot open /proc: %s", strerror(errno)); return -1; }
    struct dirent *e;
    while ((e = readdir(d)) != NULL) {
        char *end;
        long pid = strtol(e->d_name, &end, 10);
        if (*end != '\0' || pid <= 0) continue;
        if (collect_process(s, (int)pid) != 0) { closedir(d); snprintf(err, errlen, "out of memory"); return -1; }
    }
    closedir(d);
    return 0;
}
#else
typedef int blockmap_source_qnx_is_qnx_only;
#endif
