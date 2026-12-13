#include "offline_lock.h"
#include "guest_sync.h"
#include <limits.h>
#include <time.h>
_Static_assert(sizeof(GuestRwLock)==56,"Bionic LP64 rwlock layout");
/* Waits sleep on the state word and the unlock wakes them (0.6.5);
 * reserved[0] counts the sleepers. */
static void pause_waiter(GuestRwLock *lock,int seen) {
    if (!guest_fast_sync()) { const struct timespec delay={.tv_nsec=1000000}; nanosleep(&delay,NULL); return; }   /* 0.6.4 */
    guest_waiters_add(&lock->reserved[0],1);
    guest_block(&lock->state,seen,2000000);
    guest_waiters_add(&lock->reserved[0],-1);
}
int guestRwInit(GuestRwLock *lock,const long *attr) {
    if (attr && *attr) return 95;
    atomic_init(&lock->state,0);
    lock->reserved[0]=0;
    return 0;
}
int guestRwRead(GuestRwLock *lock) {
    for (;;) {
        int value=atomic_load_explicit(&lock->state,memory_order_relaxed);
        if (value==INT_MAX) return 11;
        if (value<0) pause_waiter(lock,value);
        else if (atomic_compare_exchange_weak_explicit(&lock->state,&value,value+1,
                     memory_order_acquire,memory_order_relaxed)) return 0;
    }
}
int guestRwWrite(GuestRwLock *lock) {
    for (;;) {
        int idle=0;
        if (atomic_compare_exchange_weak_explicit(&lock->state,&idle,-1,
                memory_order_acquire,memory_order_relaxed)) return 0;
        if (idle) pause_waiter(lock,idle);
    }
}
int guestRwUnlock(GuestRwLock *lock) {
    int value=atomic_load_explicit(&lock->state,memory_order_relaxed);
    while (value) {
        int next=value<0 ? 0 : value-1;
        if (atomic_compare_exchange_weak_explicit(&lock->state,&value,next,
                memory_order_seq_cst,memory_order_relaxed)) {
            if (guest_waiters(&lock->reserved[0])) guest_wake(&lock->state,-1);
            return 0;
        }
    }
    return 1;
}
int verify_rwlock(FILE *log) {
    GuestRwLock lock={0};
    int ok=!guestRwInit(&lock,NULL) && !guestRwRead(&lock) && !guestRwRead(&lock)
           && !guestRwUnlock(&lock) && !guestRwUnlock(&lock) && !guestRwWrite(&lock)
           && !guestRwUnlock(&lock) && atomic_load(&lock.state)==0;
    fprintf(log,"RWLOCK_BASIC passed=%d\n",ok);
    return ok ? 0 : 21;
}
