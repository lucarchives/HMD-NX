#pragma once
/* gm_gl.c: GL entry points replaced for the runner (ASTC support). */
void *gm_gl_override(const char *name);      /* NULL: use the driver's */
void *gmEglGetProcAddress(const char *name);
#ifdef __SWITCH__
#include <EGL/egl.h>
void gm_splash(EGLDisplay dpy,EGLSurface surf);   /* the APK's assets/splash.png */
void gm_cursor_draw(float x,float y,int width,int height);   /* controller pointer, 1280x720 coords */
#endif
#include <stddef.h>
#include <stdint.h>
uint8_t *gm_png_rgba(const uint8_t *png,size_t len,int *w,int *h);

/* Uploads and shader builds since the last call (0.6.8). */
typedef struct { unsigned uploads, upload_kb, compiles, links; unsigned long long upload_us, shader_us; } GmGlCounts;
void gm_gl_counts_take(GmGlCounts *out);
void gm_progress_draw(int done,int total,int width,int height);   /* loading bar, 0.7.0 */
void gm_progress_begin(void);   /* loads the splash image behind the bar */
void gm_progress_end(void);
