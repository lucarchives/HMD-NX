/* Thread placement. libnx starts every pthread on the process's default
 * core (core 0) and keeps it there, so the runner's game thread, OpenAL's
 * mixer and the runner's loading and audio threads all shared one core of
 * the three an application may use. Every new thread now goes to cores 1-2
 * (first ideal core alternating); the runner's game thread pins itself to
 * core 0 (nx_cores_pin_game). A file switch/hmd/one-core turns this off. */
#ifdef __SWITCH__
#include "nx_cores.h"
#include "diag.h"
#include "gm_host.h"
#include <switch.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <sys/stat.h>

int __real_pthread_create(pthread_t *,const pthread_attr_t *,void *(*)(void *),void *);

static int enabled=-1;
static atomic_uint created;
static int on(void) {
    if (enabled<0) { struct stat st; enabled=stat("sdmc:" GM_HOME "/one-core",&st)!=0 && stat("sdmc:" GM_HOME "/safe-mode",&st)!=0; }
    return enabled;
}
typedef struct { void *(*fn)(void *); void *arg; } Start;
static void *placed(void *p) {
    Start s=*(Start *)p;
    free(p);
    unsigned n=atomic_fetch_add(&created,1);
    int core=1+(int)(n&1);
    Result rc=svcSetThreadCoreMask(threadGetCurHandle(),core,0x6);
    if (n<24) diag_log("THREAD_CORE n=%u core=%d rc=0x%x fn=%p",n,core,rc,(void *)s.fn);
    return s.fn(s.arg);
}
int __wrap_pthread_create(pthread_t *t,const pthread_attr_t *a,void *(*fn)(void *),void *arg) {
    if (!on()) return __real_pthread_create(t,a,fn,arg);
    Start *s=malloc(sizeof *s);
    if (!s) return __real_pthread_create(t,a,fn,arg);
    s->fn=fn; s->arg=arg;
    int rc=__real_pthread_create(t,a,placed,s);
    if (rc) free(s);
    return rc;
}
void nx_cores_pin_game(void) {
    if (!on()) { diag_log("THREAD_CORE off (one-core)"); return; }
    Result rc=svcSetThreadCoreMask(threadGetCurHandle(),0,0x1);
    diag_log("THREAD_CORE game thread -> core 0 rc=0x%x",rc);
}
#endif
