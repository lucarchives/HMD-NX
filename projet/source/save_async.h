#pragma once
#include <stdio.h>
/* Deferred save writes: see save_async.c. */
FILE *sa_open(const char *path,const char *mode);   /* NULL: not deferred */
int sa_close(FILE *f,int *handled);
void sa_drain(void);                                /* wait for every write */
void sa_sync(const char *path);                     /* drain if path is under files/ */
