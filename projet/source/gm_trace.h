#pragma once
#include <stdint.h>
/* gm_trace.c: logs the game's controller-related built-in calls. */
void gm_trace_install(uintptr_t module_base);
void gm_trace_report(void);
/* Marks the runner's pad connected/disconnected; 0 if not known yet. */
int gm_trace_pad_plug(int on);
