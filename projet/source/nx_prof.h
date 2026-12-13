#pragma once
#include <stdint.h>
/* Sampling profiler of the game thread: see nx_prof.c. */
void nx_prof_start(uintptr_t yoyo_base,uintptr_t yoyo_size);   /* from the game thread */
void nx_prof_active(int on);                                   /* around Process */
void nx_prof_report(void);                                     /* at exit */
