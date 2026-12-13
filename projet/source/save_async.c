/* Deferred save writes (0.6.2). The game writes save_data.json and
 * global.json (and their Backup copies) several times per round, from
 * the game thread: each fopen/fwrite/fclose on the SD card held a frame
 * for tens to hundreds of ms. A write-only file under files/ now goes to
 * memory; fclose hands the bytes to a writer thread on another core.
 *
 * Order and freshness: jobs are written in order, an older job for the
 * same path is dropped when a newer one is queued, and any other access
 * to files/ (read, stat, rename, remove) waits for the queue to empty, so
 * the game never sees an older file than it wrote. Exits drain the queue. */
#include "save_async.h"
#include "diag.h"
#include <errno.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#define MAX_OPEN 16
#define MAX_JOBS 32

typedef struct { FILE *f; char *buf; size_t len; char path[512]; } Open;
typedef struct { char *buf; size_t len; char path[512]; } Job;

static pthread_mutex_t lock=PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t wake=PTHREAD_COND_INITIALIZER, idle=PTHREAD_COND_INITIALIZER;
static Open opened[MAX_OPEN];
static Job jobs[MAX_JOBS];
static int njobs, busy, started, disabled=-1;
static atomic_int pending;   /* jobs queued or being written: a cheap check for sa_sync */
static pthread_t writer;

static int enabled(void) {
    if (disabled<0) {
        struct stat st;
        disabled=!stat("sdmc:/switch/hmd/sync-saves",&st);
        if (disabled) diag_log("SAVE_ASYNC off: sync-saves");
    }
    return !disabled;
}
static int in_files(const char *p) { return p && strstr(p,"/switch/hmd/files/"); }

static void write_job(const Job *j) {
    FILE *f=fopen(j->path,"wb");
    size_t n=f ? fwrite(j->buf,1,j->len,f) : 0;
    int rc=f ? fclose(f) : -1;
    static unsigned logged;
    if (!f || n!=j->len || rc || logged++<12)
        diag_log("SAVE_ASYNC wrote path=%s bytes=%zu ok=%d",j->path,j->len,f && n==j->len && !rc);
}
static void *writer_main(void *arg) {
    (void)arg;
    pthread_mutex_lock(&lock);
    for (;;) {
        while (!njobs) pthread_cond_wait(&wake,&lock);
        Job j=jobs[0];
        memmove(jobs,jobs+1,(size_t)(--njobs)*sizeof *jobs);
        busy=1;
        pthread_mutex_unlock(&lock);
        write_job(&j);
        free(j.buf);
        pthread_mutex_lock(&lock);
        busy=0;
        atomic_fetch_sub(&pending,1);
        if (!njobs) pthread_cond_broadcast(&idle);
    }
    return NULL;
}

FILE *sa_open(const char *path,const char *mode) {
    if (!mode || mode[0]!='w' || strchr(mode,'+') || !in_files(path) || !enabled()) return NULL;
    if (strlen(path)>=sizeof opened[0].path) return NULL;
    pthread_mutex_lock(&lock);
    if (!started) {
        started=pthread_create(&writer,NULL,writer_main,NULL)==0 ? 1 : -1;
        diag_log("SAVE_ASYNC writer %s",started==1 ? "started" : "failed");
    }
    Open *o=NULL;
    if (started==1) for (int i=0;i<MAX_OPEN && !o;++i) if (!opened[i].f) o=opened+i;
    FILE *f=NULL;
    if (o) {
        o->buf=NULL; o->len=0;
        f=open_memstream(&o->buf,&o->len);
        if (f) { o->f=f; strcpy(o->path,path); }
    }
    pthread_mutex_unlock(&lock);
    return f;
}

int sa_close(FILE *f,int *handled) {
    *handled=0;
    if (!f || !started) return 0;
    pthread_mutex_lock(&lock);
    Open *o=NULL;
    for (int i=0;i<MAX_OPEN && !o;++i) if (opened[i].f==f) o=opened+i;
    if (!o) { pthread_mutex_unlock(&lock); return 0; }
    *handled=1;
    int rc=fclose(f);          /* sets o->buf and o->len */
    o->f=NULL;
    /* A newer write of the same file replaces a queued one. */
    for (int i=0;i<njobs;++i) if (!strcmp(jobs[i].path,o->path)) {
        free(jobs[i].buf);
        memmove(jobs+i,jobs+i+1,(size_t)(njobs-i-1)*sizeof *jobs);
        --njobs; --i;
        atomic_fetch_sub(&pending,1);
    }
    while (njobs==MAX_JOBS) pthread_cond_wait(&idle,&lock);
    Job *j=jobs+njobs++;
    j->buf=o->buf; j->len=o->len; strcpy(j->path,o->path);
    o->buf=NULL;
    atomic_fetch_add(&pending,1);
    pthread_cond_signal(&wake);
    pthread_mutex_unlock(&lock);
    return rc;
}

void sa_drain(void) {
    if (started!=1) return;
    pthread_mutex_lock(&lock);
    while (njobs || busy) pthread_cond_wait(&idle,&lock);
    pthread_mutex_unlock(&lock);
}

void sa_sync(const char *path) {
    if (atomic_load(&pending) && in_files(path)) sa_drain();
}
