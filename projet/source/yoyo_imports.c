/* libc imports of libyoyo.so (GameMaker runner) that Gambonanza's Unity
 * libraries did not use. Bionic fortify (_chk) functions drop their size
 * checks; the rest follow bionic's arm64 layouts. */
#define _GNU_SOURCE 1
#include "yoyo_imports.h"
#include "port_libc.h"
#include "port_os.h"
#include "guest_files.h"
#include "posix_tail.h"
#include "final_imports.h"
#include "diag.h"
#include "save_async.h"
#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>
#include <wctype.h>
#include <dirent.h>
#include <malloc.h>
#include <fcntl.h>

void *yyMemcpyChk(void *d,const void *s,size_t n,size_t cap) { (void)cap; return memcpy(d,s,n); }
void *yyMemmoveChk(void *d,const void *s,size_t n,size_t cap) { (void)cap; return memmove(d,s,n); }
void *yyMemsetChk(void *d,int c,size_t n,size_t cap) { (void)cap; return memset(d,c,n); }
char *yyStrcatChk(char *d,const char *s,size_t cap) { (void)cap; return strcat(d,s); }
char *yyStrcpyChk(char *d,const char *s,size_t cap) { (void)cap; return strcpy(d,s); }
char *yyStrncpyChk(char *d,const char *s,size_t n,size_t cap) { (void)cap; return strncpy(d,s,n); }
char *yyStrncpyChk2(char *d,const char *s,size_t n,size_t dcap,size_t scap) { (void)dcap; (void)scap; return strncpy(d,s,n); }
char *yyStrncatChk(char *d,const char *s,size_t n,size_t cap) { (void)cap; return strncat(d,s,n); }
char *yyStrchrChk(const char *s,int c,size_t cap) { (void)cap; return strchr(s,c); }
int yyVsprintfChk(char *d,int flags,size_t cap,const char *fmt,va_list ap) {
    (void)flags;
    return cap==(size_t)-1 ? vsprintf(d,fmt,ap) : vsnprintf(d,cap,fmt,ap);
}
int yyVsnprintfChk(char *d,size_t n,int flags,size_t cap,const char *fmt,va_list ap) {
    (void)flags; (void)cap;
    return vsnprintf(d,n,fmt,ap);
}
ssize_t yyReadChk(int fd,void *b,size_t n,size_t cap) { (void)cap; return read(fd,b,n); }
int yyOpen2(const char *path,int flags) { return gfOpen(path,flags,0); }
void yyFdClr(int fd,void *set,size_t size) {
    if (fd>=0 && (size_t)fd/8<size) ((unsigned char *)set)[fd/8]&=(unsigned char)~(1u<<(fd%8));
}
void yyExit(int code) {
    diag_log("GUEST__EXIT code=%d caller=%p",code,__builtin_return_address(0));
    sa_drain();
    _exit(code);
}
int yyGetPgid(int pid) { (void)pid; return portProcId(); }
int yyGetPpid(void) { return 1; }
int yySigPending(uint64_t *set) { if (set) *set=0; return 0; }
int yySigProcMask(int how,const uint64_t *set,uint64_t *old) { return nxThreadSigmask(how,set,old); }
/* struct rusage on arm64 Linux: 2 timevals then 14 longs. */
int yyGetRusage(int who,void *out) { (void)who; if (out) memset(out,0,144); return 0; }
void yyPerror(const char *s) { diag_log("GUEST_PERROR %s: %s",s ? s : "",strerror(errno)); }
char *yyStrcasestr(const char *h,const char *n) {
    size_t k=strlen(n);
    for (;*h;++h) if (!strncasecmp(h,n,k)) return (char *)h;
    return k ? NULL : (char *)h;
}
int yyIswlower(wint_t c) { return iswlower(c); }
int yyIswupper(wint_t c) { return iswupper(c); }
wint_t yyTowupper(wint_t c) { return towupper(c); }
int yyPutc(int c,FILE *s) { return fputc(c,portStream(s)); }
int yySetvbuf(FILE *s,char *b,int mode,size_t n) {
    /* bionic: _IOFBF 0, _IOLBF 1, _IONBF 2 (newlib uses the same values). */
    return setvbuf(portStream(s),b,mode,n);
}
int yyFgetpos(FILE *s,int64_t *pos) {
    off_t p=ftello(portStream(s));
    if (p<0) return -1;
    *pos=p; return 0;
}
const char *yyGetProgname(void) { return "com.bscotch.hmd"; }
int yyMkstemp(char *tmpl) {
    size_t n=tmpl ? strlen(tmpl) : 0;
    if (n<6 || strcmp(tmpl+n-6,"XXXXXX")) { errno=EINVAL; return -1; }
    static const char set[]="abcdefghijklmnopqrstuvwxyz0123456789";
    for (int tries=0;tries<100;++tries) {
        for (int i=0;i<6;++i) tmpl[n-6+i]=set[rand()%36];
        int fd=gfOpen(tmpl,0x2|0x40|0x80,0600);   /* O_RDWR|O_CREAT|O_EXCL (bionic) */
        if (fd>=0 || errno!=EEXIST) return fd;
    }
    return -1;
}
int yyFstatfs(int fd,void *out) { (void)fd; return portStatfs("/",out); }
int yyFstatvfs(int fd,void *out) { (void)fd; return nxStatvfs("/",out); }
const char *yyGaiStrerror(int e) { (void)e; return "network unavailable (offline port)"; }
intptr_t yySendto(int fd,const void *b,size_t n,int flags,const void *addr,unsigned len) {
    (void)fd; (void)b; (void)n; (void)flags; (void)addr; (void)len;
    errno=ENETUNREACH; return -1;
}
time_t yyTimegm(GTm *tm) { return portMktime(tm); }
const char *yyIfIndexToName(unsigned i,char *buf) { (void)i; (void)buf; errno=ENXIO; return NULL; }

/* scandir with bionic dirents (copied from portReadDir's entries). */
typedef struct { uint64_t ino; int64_t off; uint16_t reclen; uint8_t type; char name[256]; } YDirent;
int yyScandir(const char *path,void *out_list,void *filter_fn,void *compare_fn) {
    YDirent ***out=out_list;
    int (*filter)(const YDirent *)=(int (*)(const YDirent *))filter_fn;
    int (*compare)(const void *,const void *)=(int (*)(const void *,const void *))compare_fn;
    char buf[512];
    DIR *d=opendir(gf_redirect(path,buf,sizeof buf));
    if (!d) return -1;
    YDirent **list=NULL; size_t count=0,cap=0;
    YDirent *e;
    while ((e=portReadDir(d))) {
        if (filter && !filter(e)) continue;
        if (count==cap) {
            cap=cap ? cap*2 : 16;
            YDirent **grown=realloc(list,cap*sizeof *list);
            if (!grown) goto fail;
            list=grown;
        }
        YDirent *copy=malloc(sizeof *copy);
        if (!copy) goto fail;
        *copy=*e; list[count++]=copy;
    }
    closedir(d);
    if (compare && count>1) qsort(list,count,sizeof *list,compare);
    *out=list;
    return (int)count;
fail:
    for (size_t i=0;i<count;++i) free(list[i]);
    free(list); closedir(d); errno=ENOMEM;
    return -1;
}
