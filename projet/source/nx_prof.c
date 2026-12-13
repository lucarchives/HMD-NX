/* Sampling profiler of the game thread (0.6.4). The 0.6.3 log showed the
 * slow frames are game-thread CPU time (game_cpu 50-80 ms, wait 1-2 ms):
 * this finds where it goes. Every 2 ms while the runner is in Process, a
 * thread on core 1-2 pauses the game thread (svcSetThreadActivity), reads
 * its pc and walks its frame-pointer chain, then lets it run again; nothing
 * here allocates or locks while the game thread is paused. Exclusive (pc)
 * and inclusive (return addresses, once per sample) counts are written at
 * exit as module offsets (Y+ libyoyo, H+ this program), resolved offline.
 * Off unless a file switch/hmd/profile exists (0.6.5). */
#ifdef __SWITCH__
#include "nx_prof.h"
#include "diag.h"
#include "gm_host.h"
#include <switch.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#define SLOTS 32768
#define DEPTH 32
typedef struct { u64 key; u32 count; } Slot;
static Slot excl[SLOTS], incl[SLOTS];
static u32 excl_lost, incl_lost;
static Handle game;
static uintptr_t ybase, ysize, stack_lo, stack_hi;
static atomic_int active, running;
static u32 samples, failures;
static pthread_t sampler;
extern char __start__[];   /* libnx: start of this program's image */

static void add(Slot *t,u64 key,u32 *lost) {
    u32 h=(u32)((key>>2)*2654435761u)&(SLOTS-1);
    for (u32 i=0;i<64;++i) {
        Slot *s=t+((h+i)&(SLOTS-1));
        if (s->key==key) { s->count++; return; }
        if (!s->key) { s->key=key; s->count=1; return; }
    }
    ++*lost;
}

static void *sample_main(void *arg) {
    (void)arg;
    u64 stack[DEPTH];
    while (atomic_load(&running)) {
        svcSleepThread(2000000);
        if (!atomic_load(&active)) continue;
        if (R_FAILED(svcSetThreadActivity(game,ThreadActivity_Paused))) { ++failures; continue; }
        ThreadContext ctx;
        Result rc=svcGetThreadContext3(&ctx,game);
        int n=0;
        if (R_SUCCEEDED(rc)) {
            stack[n++]=ctx.pc.x;
            stack[n++]=ctx.lr;          /* leaf functions have not saved lr yet */
            u64 fp=ctx.fp;
            while (n<DEPTH && fp>=ctx.sp && fp+16<=stack_hi && !(fp&7)) {
                u64 next=((u64 *)fp)[0], ret=((u64 *)fp)[1];
                if (ret) stack[n++]=ret;
                if (next<=fp) break;
                fp=next;
            }
        }
        svcSetThreadActivity(game,ThreadActivity_Runnable);
        if (R_FAILED(rc)) { ++failures; continue; }
        ++samples;
        add(excl,stack[0],&excl_lost);
        for (int i=1;i<n;++i) {
            int seen=0;
            for (int j=1;j<i && !seen;++j) seen=stack[j]==stack[i];
            if (!seen) add(incl,stack[i],&incl_lost);
        }
    }
    return NULL;
}

void nx_prof_start(uintptr_t yoyo_base,uintptr_t yoyo_size) {
    struct stat st;
    /* 0.6.5: a measurement tool, off unless switch/hmd/profile exists. */
    if (stat("sdmc:" GM_HOME "/profile",&st) || !stat("sdmc:" GM_HOME "/safe-mode",&st)) { diag_log("PROFILE off (no profile file)"); return; }
    MemoryInfo mi; u32 pi;
    uintptr_t sp=(uintptr_t)__builtin_frame_address(0);
    if (R_FAILED(svcQueryMemory(&mi,&pi,sp))) { diag_log("PROFILE off: stack unknown"); return; }
    stack_lo=mi.addr; stack_hi=mi.addr+mi.size;
    game=threadGetCurHandle(); ybase=yoyo_base; ysize=yoyo_size;
    atomic_store(&running,1);
    int rc=pthread_create(&sampler,NULL,sample_main,NULL);
    diag_log("PROFILE start rc=%d stack=0x%lx-0x%lx host=%p",rc,(unsigned long)stack_lo,(unsigned long)stack_hi,(void *)__start__);
    if (rc) atomic_store(&running,0);
}
void nx_prof_active(int on) { atomic_store(&active,on); }

static void where(char *out,size_t n,u64 a) {
    if (a>=ybase && a<ybase+ysize) snprintf(out,n,"Y+0x%lx",(unsigned long)(a-ybase));
    else if (a>=(u64)(uintptr_t)__start__ && a<(u64)(uintptr_t)__start__+0x4000000) snprintf(out,n,"H+0x%lx",(unsigned long)(a-(uintptr_t)__start__));
    else snprintf(out,n,"?0x%lx",(unsigned long)a);
}
static void top(const char *tag,Slot *t,unsigned want) {
    for (unsigned k=0;k<want;++k) {
        Slot *best=NULL;
        for (u32 i=0;i<SLOTS;++i) if (t[i].count && (!best || t[i].count>best->count)) best=t+i;
        if (!best) break;
        char w[40]; where(w,sizeof w,best->key);
        diag_log("%s %s %u %.2f%%",tag,w,best->count,samples ? 100.0*best->count/samples : 0.0);
        best->count=0;
    }
}
void nx_prof_report(void) {
    if (!atomic_load(&running)) return;
    atomic_store(&active,0); atomic_store(&running,0);
    pthread_join(sampler,NULL);
    diag_log("PROFILE samples=%u failures=%u lost=%u/%u",samples,failures,excl_lost,incl_lost);
    top("PROF_PC",excl,120);
    top("PROF_IN",incl,200);
}
#else
#include "nx_prof.h"
void nx_prof_start(uintptr_t b,uintptr_t s) { (void)b; (void)s; }
void nx_prof_active(int on) { (void)on; }
void nx_prof_report(void) {}
#endif
