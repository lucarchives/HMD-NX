#include "diag.h"
#include "guest_sync.h"
#include "port_signals.h"
#include "platform.h"
#include <errno.h>
#include <limits.h>
#include <stdint.h>
#include <sys/stat.h>
#ifdef __SWITCH__
#include <switch.h>
#else
#include <pthread.h>
#endif

_Static_assert(sizeof(GMutex)==40 && sizeof(GCond)==48 && sizeof(GSem)==16,"Bionic LP64 sizes");
static atomic_uint next_id=1;
static _Thread_local unsigned current_id;
static unsigned owner_id(void) {
    if (!current_id) current_id=atomic_fetch_add(&next_id,1);
    return current_id;
}
/* Every wait of a guest mutex, condition or semaphore passes here: a safe
 * point where signals from pthread_kill (Boehm's stop-the-world) run. */
static void pause_short(void) {
    psig_safepoint();
    const struct timespec ts={0,500000};
    nanosleep(&ts,NULL);
    psig_safepoint();
}
/* 0.6.4's profile: every wait polled with 0.5-1 ms sleeps, so a thread
 * woke up to 1 ms after the lock, condition or semaphore it waited for was
 * ready (and idle runner workers woke 2000 times a second). Waits now
 * sleep in the kernel on the word that changes (svcWaitForAddress) and
 * the releasing side wakes them; a per-object waiter count (in the bionic
 * structures' reserved words, zero in a static initializer) spares the
 * system call when nobody waits. The 2 ms cap keeps the old behaviour as
 * a fallback if a wake were ever missed. */
/* 0.6.7: kernel waits lagged more than polling on the console (0.6.5 and
 * 0.6.6 logs, user reports): polling with 0.5 ms sleeps, as in 0.6.4, is
 * the default again; a file switch/hmd/fast-sync turns kernel waits on. */
int guest_fast_sync(void) {
    static int v=-1;
    if (v<0) { struct stat st; v=!stat("sdmc:/switch/hmd/fast-sync",&st); diag_log("SYNC %s",v ? "kernel waits (fast-sync)" : "polling (0.6.4)"); }
    return v;
}
void guest_block(void *addr,int expect,long long ns) {
    if (ns<=0 || ns>2000000) ns=2000000;
    psig_safepoint();
#ifdef __SWITCH__
    if (!guest_fast_sync()) { const struct timespec ts={0,500000}; nanosleep(&ts,NULL); }
    else svcWaitForAddress(addr,ArbitrationType_WaitIfEqual,expect,ns);
#else
    if (__atomic_load_n((int *)addr,__ATOMIC_SEQ_CST)==expect) { const struct timespec ts={0,ns}; nanosleep(&ts,NULL); }
#endif
    psig_safepoint();
}
void guest_wake(void *addr,int count) {
#ifdef __SWITCH__
    if (guest_fast_sync()) svcSignalToAddress(addr,SignalType_Signal,0,count);
#else
    (void)addr; (void)count;
#endif
}
int gmAttrInit(long *a) { *a=0; return 0; }
int gAttrDestroy(long *a) { *a=0; return 0; }
int gmAttrSet(long *a,int kind) {
    if (kind<0 || kind>2) return 22;
    *a=kind; return 0;
}
int gmInit(GMutex *m,const long *a) {
    long kind=a ? *a : 0;
    if (kind<0 || kind>2) return 95;
    m->kind=(int)kind<<14; m->depth=0; atomic_init(&m->owner,0); m->reserved[0]=0;
    return 0;
}
int gmDestroy(GMutex *m) { return atomic_load(&m->owner) ? 16 : 0; }
int gmTry(GMutex *m) {
    if (m->kind!=0 && m->kind!=0x4000 && m->kind!=0x8000) return 95;
    unsigned me=owner_id(), idle=0;
    if (atomic_compare_exchange_strong(&m->owner,&idle,me)) {
        m->depth=1; return 0;
    }
    if (idle==me && m->kind==0x4000) {
        if (m->depth==UINT_MAX) return 11;
        ++m->depth; return 0;
    }
    return 16;
}
int gmLock(GMutex *m) {
    int rc=gmTry(m);
    if (rc!=16) return rc;
    if (m->kind==0x8000 && atomic_load(&m->owner)==owner_id()) return 35;
    diag_wait_enter("mutex",m);
    guest_waiters_add(&m->reserved[0],1);
    while ((rc=gmTry(m))==16) {
        unsigned cur=atomic_load(&m->owner);
        if (cur) guest_block(&m->owner,(int)cur,2000000);
    }
    guest_waiters_add(&m->reserved[0],-1);
    diag_wait_leave();
    return rc;
}
int gmUnlock(GMutex *m) {
    if (atomic_load(&m->owner)!=owner_id()) return 1;
    if (!--m->depth) {
        atomic_store(&m->owner,0);
        if (guest_waiters(&m->reserved[0])) guest_wake(&m->owner,1);
    }
    return 0;
}

typedef struct GuestWaiter {
    GCond *cond;
    atomic_int ready;
    struct GuestWaiter *next;
} GuestWaiter;
static GuestWaiter *waiters;
static atomic_flag list_guard=ATOMIC_FLAG_INIT;
/* The guard is held for a few instructions: spin, then yield, and only
 * then sleep (0.6.6: a sleep of 0.5 ms here, right after a wake, made the
 * game thread late on every job it waited for in 0.6.5). */
static void take_list(void) {
    if (!guest_fast_sync()) { while (atomic_flag_test_and_set(&list_guard)) pause_short(); return; }
    for (unsigned n=0;atomic_flag_test_and_set(&list_guard);++n) {
#ifdef __SWITCH__
        if (n<64) __asm__ volatile("yield");
        else if (n<4096) svcSleepThread(0);
        else pause_short();
#else
        if (n>=64) pause_short();
#endif
    }
}
static void drop_list(void) { atomic_flag_clear(&list_guard); }
int gcAttrSet(long *a,int id) {
    if (id!=0 && id!=1) return 22;
    *a=id; return 0;
}
int gcInit(GCond *c,const long *a) {
    long id=a ? *a : 0;
    if (id!=0 && id!=1) return 95;
    c->clock=(int)id; return 0;
}
int gcDestroy(GCond *c) {
    int rc=0; take_list();
    for (GuestWaiter *w=waiters;w;w=w->next) if (w->cond==c) { rc=16; break; }
    drop_list(); return rc;
}
static int wait_on(GCond *c,GMutex *m,const struct timespec *end) {
    if (c->clock!=0 && c->clock!=1) return 95;
    if (end && (end->tv_nsec<0 || end->tv_nsec>=1000000000L)) return 22;
    if (atomic_load(&m->owner)!=owner_id() || m->depth!=1) return 22;
    GuestWaiter w={.cond=c};
    take_list();
    w.next=waiters; waiters=&w;
    gmUnlock(m);
    drop_list();
    int rc=0;
    diag_wait_enter(end ? "cond_timed" : "cond",c);
    while (!atomic_load(&w.ready)) {
        long long left=2000000;
        if (end) {
            struct timespec now;
            if (guestClockTime(c->clock,&now)) { rc=22; break; }
            if (now.tv_sec>end->tv_sec || (now.tv_sec==end->tv_sec && now.tv_nsec>=end->tv_nsec)) { rc=110; break; }
            left=(long long)(end->tv_sec-now.tv_sec)*1000000000LL+(end->tv_nsec-now.tv_nsec);
        }
        guest_block(&w.ready,0,left);
    }
    diag_wait_leave();
    take_list();
    GuestWaiter **link=&waiters;
    while (*link!=&w) link=&(*link)->next;
    *link=w.next;
    if (atomic_load(&w.ready)) rc=0;
    drop_list();
    int lock_rc=gmLock(m);
    return lock_rc ? lock_rc : rc;
}
int gcWait(GCond *c,GMutex *m) { return wait_on(c,m,NULL); }
int gcTimed(GCond *c,GMutex *m,const struct timespec *t) { return wait_on(c,m,t); }
/* Waiters are marked under the guard and woken after it is released, so
 * a woken thread does not find the guard taken. A waiter may have left
 * by then: its word is on its stack, still mapped, and a stray wake there
 * is harmless (every wait re-checks its condition). */
static int wake(GCond *c,int all) {
    atomic_int *ready[32];
    int n=0;
    take_list();
    for (GuestWaiter *w=waiters;w;w=w->next) {
        if (w->cond==c && !atomic_exchange(&w->ready,1)) {
            if (n<32) ready[n++]=&w->ready;
            else guest_wake(&w->ready,1);
            if (!all) break;
        }
    }
    drop_list();
    for (int i=0;i<n;++i) guest_wake(ready[i],1);
    return 0;
}
int gcSignal(GCond *c) { return wake(c,0); }
int gcBroadcast(GCond *c) { return wake(c,1); }

int gsInit(GSem *s,int shared,unsigned n) {
    if (shared || n>INT_MAX) { errno=shared ? ENOTSUP : EINVAL; return -1; }
    atomic_init(&s->value,n); s->reserved[0]=0; return 0;
}
int gsDestroy(GSem *s) { (void)s; return 0; }
int gsValue(GSem *s,int *out) { *out=(int)atomic_load(&s->value); return 0; }
int gsPost(GSem *s) {
    unsigned n=atomic_load(&s->value);
    do {
        if (n==INT_MAX) { errno=EOVERFLOW; return -1; }
    } while (!atomic_compare_exchange_weak(&s->value,&n,n+1));
    if (guest_waiters((int *)&s->reserved[0])) guest_wake(&s->value,1);
    return 0;
}
static void sem_leave(GSem *s) { diag_wait_leave(); guest_waiters_add((int *)&s->reserved[0],-1); }
int gsTimedWait(GSem *s,const struct timespec *end) {
    int waiting=0;
    for (;;) {
        unsigned n=atomic_load(&s->value);
        if (n) {
            if (atomic_compare_exchange_weak(&s->value,&n,n-1)) { if (waiting) sem_leave(s); return 0; }
            continue;
        }
        if (!waiting) { waiting=1; diag_wait_enter(end ? "sem_timed" : "sem",s); guest_waiters_add((int *)&s->reserved[0],1); }
        if (end) {
            struct timespec now;
            if (end->tv_nsec<0 || end->tv_nsec>=1000000000L) {sem_leave(s);errno=22;return -1;}
            if (guestClockTime(0,&now)) { sem_leave(s); return -1; }
            if (now.tv_sec>end->tv_sec || (now.tv_sec==end->tv_sec && now.tv_nsec>=end->tv_nsec)) {
                sem_leave(s); errno=110;return -1;
            }
        }
        long long left=2000000;
        if (end) {
            struct timespec now;
            if (!guestClockTime(0,&now)) left=(long long)(end->tv_sec-now.tv_sec)*1000000000LL+(end->tv_nsec-now.tv_nsec);
        }
        guest_block(&s->value,0,left);
    }
}

int gsWait(GSem *s) {return gsTimedWait(s,NULL);}

typedef struct { GMutex mutex; GCond cond; GSem done; int seen; } SyncTest;
static void notify_worker(void *arg) {
    SyncTest *s=arg;
    gmLock(&s->mutex); s->seen=1; gcSignal(&s->cond); gmUnlock(&s->mutex); gsPost(&s->done);
}
#ifndef __SWITCH__
static void *host_worker(void *p) { notify_worker(p); return NULL; }
#endif
int guest_sync_test(FILE *log) {
    SyncTest s={0};
    long attr=0; GMutex rec={0};
    int ok=!gmAttrSet(&attr,1) && !gmInit(&rec,&attr) && !gmLock(&rec) && !gmTry(&rec)
           && !gmUnlock(&rec) && !gmUnlock(&rec) && !gmDestroy(&rec);
    gmLock(&s.mutex);
    struct timespec past={0};
    int timed=gcTimed(&s.cond,&s.mutex,&past)==110;
    gsInit(&s.done,0,0);
    ok=ok && gsTimedWait(&s.done,&past)==-1 && errno==110 && !gsPost(&s.done) && !gsTimedWait(&s.done,&past);
#ifdef __SWITCH__
    Thread t;
    Result rc=threadCreate(&t,notify_worker,&s,NULL,0x10000,0x2c,-2);
    int made=R_SUCCEEDED(rc);
    int started=made && R_SUCCEEDED(threadStart(&t));
#else
    pthread_t t;
    int started=!pthread_create(&t,NULL,host_worker,&s);
#endif
    struct timespec end;
    int clock_ok=!guestClockTime(0,&end);
    if (clock_ok) end.tv_sec+=3;
    int wait_ok=started && clock_ok;
    while (wait_ok && !s.seen) wait_ok=!gcTimed(&s.cond,&s.mutex,&end);
    gmUnlock(&s.mutex);
#ifdef __SWITCH__
    if (started) threadWaitForExit(&t);
    if (made) threadClose(&t);
#else
    if (started) pthread_join(t,NULL);
#endif
    int tokens=0; gsValue(&s.done,&tokens);
    ok=ok && timed && wait_ok && s.seen && tokens==1 && !gsWait(&s.done)
       && !gsDestroy(&s.done) && !gcDestroy(&s.cond) && !gmDestroy(&s.mutex);
    fprintf(log,"SYNC_BATCH timed=%d signaled=%d token=%d passed=%d\n",timed,wait_ok,tokens,ok);
    return ok ? 0 : 24;
}
