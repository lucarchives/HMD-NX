#pragma once
#include "guest_services.h"
#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <sys/types.h>
#include <wchar.h>
void *yyMemcpyChk(void *,const void *,size_t,size_t);
void *yyMemmoveChk(void *,const void *,size_t,size_t);
void *yyMemsetChk(void *,int,size_t,size_t);
char *yyStrcatChk(char *,const char *,size_t);
char *yyStrcpyChk(char *,const char *,size_t);
char *yyStrncpyChk(char *,const char *,size_t,size_t);
char *yyStrncpyChk2(char *,const char *,size_t,size_t,size_t);
char *yyStrncatChk(char *,const char *,size_t,size_t);
char *yyStrchrChk(const char *,int,size_t);
int yyVsprintfChk(char *,int,size_t,const char *,va_list);
int yyVsnprintfChk(char *,size_t,int,size_t,const char *,va_list);
ssize_t yyReadChk(int,void *,size_t,size_t);
int yyOpen2(const char *,int);
void yyFdClr(int,void *,size_t);
void yyExit(int);
int yyGetPgid(int);
int yyGetPpid(void);
int yySigPending(uint64_t *);
int yySigProcMask(int,const uint64_t *,uint64_t *);
int yyGetRusage(int,void *);
void yyPerror(const char *);
char *yyStrcasestr(const char *,const char *);
int yyIswlower(wint_t);
int yyIswupper(wint_t);
wint_t yyTowupper(wint_t);
int yyPutc(int,FILE *);
int yySetvbuf(FILE *,char *,int,size_t);
int yyFgetpos(FILE *,int64_t *);
const char *yyGetProgname(void);
int yyMkstemp(char *);
int yyFstatfs(int,void *);
int yyFstatvfs(int,void *);
const char *yyGaiStrerror(int);
intptr_t yySendto(int,const void *,size_t,int,const void *,unsigned);
time_t yyTimegm(GTm *);
const char *yyIfIndexToName(unsigned,char *);
int yyScandir(const char *,void *,void *,void *);
/* AAsset entry points imported directly from libandroid.so (apk_assets.c). */
void *yyAssetManagerFromJava(void *,void *);
void *yyAssetOpen(void *,const char *,int);
int yyAssetRead(void *,void *,size_t);
int64_t yyAssetSeek(void *,int64_t,int);
void yyAssetClose(void *);
int64_t yyAssetLength(void *);
