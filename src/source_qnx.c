/* blockmap: live collector for QNX 8.0, reading /proc/<pid>/ctl with devctl().
 *
 * Built and run on QNX SDP 8.0 (x86_64, QEMU), 2026-11-30.
 *
 * Mutex owners are not reported by DCMD_PROC_TIDSTATUS. blockmap reads the waiter's mutex
 * from its address space and decodes __owner. blocked.sync.id is the address of the
 * __owner word itself (pidin shows the mutex 4 bytes lower, at the start of the struct). The
 * encoding is not documented; measured on QNX 8.0 (demos/probe_owner.c): bit 31 = waiters,
 * bits 16-30 = owner pid & 0x7fff, bits 0-15 = owner tid. Needs read access to `as`
 * (root, or the PROCMGR_AID_XPROCESS_MEM_READ ability); without it the owner stays unknown.
 *
 * Because that layout is undocumented, blockmap checks it on the running system before trusting
 * it (owner_selfcheck below): it locks a mutex of its own in one thread, blocks a second thread
 * on it, and reads the second thread back through exactly the path used for every other
 * process (DCMD_PROC_TIDSTATUS, blocked.sync.id, /proc/<pid>/as). Only if the decoded owner is
 * the locking thread are mutex owners reported; otherwise they are left unknown and blockmap
 * says so. Message-passing and join waits do not depend on it.
 * SPDX-License-Identifier: Apache-2.0 */
#ifdef __QNXNTO__
#include "model.h"

#include <devctl.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <pthread.h>
#include <sys/neutrino.h>
#include <sys/procfs.h>
#include <sys/states.h>
#include <stdint.h>

static const char *state_name(unsigned st)
{
    static const char *names[] = {
        "DEAD", "RUNNING", "READY", "STOPPED", "SEND", "RECEIVE", "REPLY", "MQ_SEND", "MQ_RECEIVE",
        "WAITPAGE", "SIGSUSPEND", "SIGWAITINFO", "NANOSLEEP", "MUTEX", "CONDVAR", "JOIN", "INTR", "SEM",
        "WAITCTX", "RWLOCK_RD", "RWLOCK_WR", "BARRIER", "PIPE", "STATE23", "CREATE", "DESTROY",
        "MUON_MUTEX", "TRACEBUF", "INTR_ATTACH", "TIMER_DELEG", "SEND_NOTIFY",
    };
    return st < sizeof names / sizeof names[0] ? names[st] : "OTHER";
}

/* Raw __owner bits of a mutex, read at the address of its __owner word; 0 if unreadable or free. */
static unsigned mutex_owner_bits(int pid, uint64_t owner_addr)
{
    char path[64];
    unsigned owner;
    snprintf(path, sizeof path, "/proc/%d/as", pid);
    int fd = open(path, O_RDONLY);
    if (fd < 0) return 0;
    ssize_t n = pread(fd, &owner, sizeof owner, (off_t)owner_addr);
    close(fd);
    if (n != (ssize_t)sizeof owner) return 0;
    if (owner == _NTO_SYNC_INITIALIZER || owner == _NTO_SYNC_DESTROYED) return 0;
    return owner & _NTO_SYNC_OWNER_MASK;
}

/* ---- self-check of the owner decoding (see the top of this file) ---- */
static pthread_mutex_t sc_mutex = PTHREAD_MUTEX_INITIALIZER;
static volatile int sc_holder_tid;
static volatile int sc_release;

static void *sc_holder(void *a)
{
    (void)a;
    pthread_mutex_lock(&sc_mutex);
    sc_holder_tid = gettid();
    while (!sc_release) usleep(1000);
    pthread_mutex_unlock(&sc_mutex);
    return NULL;
}

static void *sc_waiter(void *a)
{
    (void)a;
    pthread_mutex_lock(&sc_mutex);
    pthread_mutex_unlock(&sc_mutex);
    return NULL;
}

static int g_owner_check = -2;                  /* -2 not run, 1 verified, 0 failed, -1 could not run */
static char g_owner_why[120] = "";

/* 1 if the owner decoding is verified on this system, 0 if it decoded wrongly, -1 if the check
 * could not run (no permission to read memory, or no thread to test with). Runs once. */
int bm_owner_selfcheck(const char **why)
{
    if (g_owner_check != -2) { if (why) *why = g_owner_why; return g_owner_check; }
    pthread_t h, w;
    int waiter_tid = 0;
    g_owner_check = -1;
    snprintf(g_owner_why, sizeof g_owner_why, "self-check could not run");
    if (pthread_create(&h, NULL, sc_holder, NULL) != 0) goto out;
    for (int i = 0; i < 1000 && !sc_holder_tid; i++) usleep(1000);
    if (pthread_create(&w, NULL, sc_waiter, NULL) != 0) { sc_release = 1; pthread_join(h, NULL); goto out; }
    char path[64];
    snprintf(path, sizeof path, "/proc/%d/ctl", getpid());
    int fd = open(path, O_RDONLY);
    procfs_status st;
    int seen = 0;
    for (int i = 0; fd >= 0 && i < 1000 && !seen; i++) {          /* wait for the waiter to block */
        for (int tid = 1;; tid = st.tid + 1) {
            memset(&st, 0, sizeof st);
            st.tid = tid;
            if (devctl(fd, DCMD_PROC_TIDSTATUS, &st, sizeof st, NULL) != EOK) break;
            if (st.state == STATE_MUTEX) { seen = 1; waiter_tid = st.tid; break; }
        }
        if (!seen) usleep(1000);
    }
    if (fd >= 0) close(fd);
    if (seen) {
        uint64_t want = (uint64_t)(uintptr_t)&sc_mutex.__owner;
        unsigned bits = mutex_owner_bits(getpid(), (uint64_t)st.blocked.sync.id);
        if ((uint64_t)st.blocked.sync.id != want) {
            g_owner_check = 0;
            snprintf(g_owner_why, sizeof g_owner_why, "blocked.sync.id is not the mutex's owner word");
        } else if (bits == 0) {
            g_owner_check = -1;
            snprintf(g_owner_why, sizeof g_owner_why, "cannot read process memory (run as root)");
        } else if ((int)(bits & 0xffffu) == sc_holder_tid && ((bits >> 16) & 0x7fffu) == ((unsigned)getpid() & 0x7fffu)) {
            g_owner_check = 1;
            snprintf(g_owner_why, sizeof g_owner_why, "owner decoded as %d-%d, the thread holding it (waiter %d)",
                     getpid(), (int)(bits & 0xffffu), waiter_tid);
        } else {
            g_owner_check = 0;
            snprintf(g_owner_why, sizeof g_owner_why, "owner word 0x%08x does not decode to %d-%d", bits, getpid(), sc_holder_tid);
        }
    }
    sc_release = 1;
    pthread_join(h, NULL);
    pthread_join(w, NULL);
out:
    if (why) *why = g_owner_why;
    return g_owner_check;
}

static void thread_name(int fd, int tid, char *out, size_t len)
{
    procfs_threadctl tc;
    memset(&tc, 0, sizeof tc);
    tc.tid = (_Uint32t)tid;
    tc.cmd = _NTO_TCTL_NAME;
    struct _thread_name *tn = (struct _thread_name *)(void *)tc.data;
    tn->new_name_len = -1;                                   /* read, do not set */
    tn->name_buf_len = (int)(sizeof tc.data - sizeof *tn);
    if (devctl(fd, DCMD_PROC_THREADCTL, &tc, sizeof tc, NULL) == EOK && tn->name_buf[0])
        snprintf(out, len, "%.*s", (int)len - 1, tn->name_buf);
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
    snprintf(out, len, "%.*s", (int)len - 1, base ? base + 1 : buf);
}

static int collect_process(bm_snapshot_t *s, int pid)
{
    char path[64], name[BM_NAME_MAX];
    snprintf(path, sizeof path, "/proc/%d/ctl", pid);
    int fd = open(path, O_RDONLY);
    if (fd < 0) return 0;                      /* gone, or not ours to read: skip, not an error */
    int ctl = open(path, O_RDWR);              /* thread names need DCMD_PROC_THREADCTL; optional */
    proc_name(pid, name, sizeof name);
    if (!bm_add_proc(s, pid, name)) { close(fd); return -1; }

    procfs_status st;
    for (int tid = 1;; tid = st.tid + 1) {
        memset(&st, 0, sizeof st);
        st.tid = tid;
        /* Returns the thread with this tid, or the next higher one; fails when none is left. */
        if (devctl(fd, DCMD_PROC_TIDSTATUS, &st, sizeof st, NULL) != EOK) break;
        bm_thread_t *t = bm_add_thread(s);
        if (!t) { close(fd); if (ctl >= 0) close(ctl); return -1; }
        t->pid = pid;
        t->tid = st.tid;
        t->prio = st.priority;
        t->real_prio = st.real_priority;
        t->blocked_ms = (st.state == STATE_RUNNING || st.state == STATE_READY) ? 0 : (int32_t)(st.nsec_since_block / 1000000u);
        snprintf(t->state, sizeof t->state, "%s", state_name(st.state));
        if (ctl >= 0) thread_name(ctl, st.tid, t->name, sizeof t->name);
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
        case STATE_MUTEX: {
            t->block = BM_MUTEX;
            t->addr = (uint64_t)st.blocked.sync.id - offsetof(struct _sync, __owner);   /* as pidin shows it */
            /* Owners only when the decoding was verified on this system (bm_owner_selfcheck). */
            unsigned bits = bm_owner_selfcheck(NULL) == 1 ? mutex_owner_bits(pid, (uint64_t)st.blocked.sync.id) : 0;
            t->on_id = (int32_t)(bits & 0xffffu);
            /* Only 15 bits of the owner's pid are kept: the waiter's own process if they match
             * (the usual, non-shared mutex), otherwise resolved after collection. */
            unsigned pidbits = (bits >> 16) & 0x7fffu;
            t->on_pid = bits == 0 ? 0 : ((unsigned)pid & 0x7fffu) == pidbits ? pid : -(int32_t)pidbits - 1;
            break;
        }
        default:
            break;
        }
    }
    close(fd);
    if (ctl >= 0) close(ctl);
    return 0;
}

int bm_collect(bm_snapshot_t *s, char *err, size_t errlen)
{
    const char *why;
    if (bm_owner_selfcheck(&why) == 0)       /* once per run; silent when verified */
        fprintf(stderr, "blockmap: mutex owners not shown: the owner layout on this system is not the one blockmap knows (%s)\n", why);
    DIR *d = opendir("/proc");
    if (!d) { snprintf(err, errlen, "cannot open /proc: %s", strerror(errno)); return -1; }
    struct dirent *e;
    while ((e = readdir(d)) != NULL) {
        char *end;
        long pid = strtol(e->d_name, &end, 10);
        if (*end != '\0' || pid <= 0 || pid == getpid()) continue;   /* not blockmap itself */
        if (collect_process(s, (int)pid) != 0) { closedir(d); snprintf(err, errlen, "out of memory"); return -1; }
    }
    closedir(d);
    /* Shared mutexes: find the one process whose low 15 pid bits match, or give up. */
    for (size_t i = 0; i < s->nthreads; i++) {
        bm_thread_t *t = &s->threads[i];
        if (t->block != BM_MUTEX || t->on_pid >= 0) continue;
        unsigned bits = (unsigned)(-(t->on_pid + 1));
        int32_t found = 0;
        for (size_t k = 0; k < s->nprocs; k++)
            if (((unsigned)s->procs[k].pid & 0x7fffu) == bits) { found = found ? -1 : s->procs[k].pid; }
        t->on_pid = found > 0 ? found : 0;
        if (found <= 0) t->on_id = 0;
    }
    return 0;
}
#else
typedef int blockmap_source_qnx_is_qnx_only;
#endif
