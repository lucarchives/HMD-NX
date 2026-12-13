#pragma once
#include <stdatomic.h>
#include <stdio.h>
#include <time.h>

typedef struct { int kind; atomic_uint owner; unsigned depth; int reserved[7]; } GMutex;
typedef struct { int clock; int reserved[11]; } GCond;
typedef struct { atomic_uint value; unsigned reserved[3]; } GSem;
int gmAttrInit(long *);
int gmAttrSet(long *,int);
int gAttrDestroy(long *);
int gmInit(GMutex *,const long *);
int gmDestroy(GMutex *);
int gmLock(GMutex *);
int gmTry(GMutex *);
int gmUnlock(GMutex *);
int gcAttrSet(long *,int);
int gcInit(GCond *,const long *);
int gcDestroy(GCond *);
int gcWait(GCond *,GMutex *);
int gcTimed(GCond *,GMutex *,const struct timespec *);
int gcSignal(GCond *);
int gcBroadcast(GCond *);
int gsInit(GSem *,int,unsigned);
int gsDestroy(GSem *);
int gsPost(GSem *);
int gsWait(GSem *);
int gsValue(GSem *,int *);
int guest_sync_test(FILE *);

int gsTimedWait(GSem *,const struct timespec *);
/* Blocking on a 32-bit word (0.6.5): sleeps while *addr==expect, at most ns
 * (and 2 ms, so signal safepoints still run); guest_wake wakes count
 * sleepers (-1: all). */
void guest_block(void *addr,int expect,long long ns);
void guest_wake(void *addr,int count);
int guest_fast_sync(void);
static inline void guest_waiters_add(int *w,int n) { __atomic_add_fetch(w,n,__ATOMIC_SEQ_CST); }
static inline int guest_waiters(int *w) { return __atomic_load_n(w,__ATOMIC_SEQ_CST); }
