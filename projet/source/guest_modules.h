#pragma once
#include <stddef.h>
#include <stdint.h>
/* Game libraries staged from the APK, mapped executable on first dlopen. */
void *guest_module_open(const char *name);
int guest_module_handle(const void *handle);
void *guest_module_sym(void *handle,const char *name);
/* Address libyoyo.so was mapped at (0 while unmapped). */
uintptr_t guest_module_base(const void *handle);
