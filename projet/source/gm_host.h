#pragma once
#include <stdio.h>
#define GM_PACKAGE "com.bscotch.hmd"
#define GM_VERSION_NAME "100.1.78"
#define GM_HOME "/switch/hmd"
/* Maps libyoyo.so, then runs the runner as Android's DemoRenderer does:
 * initGLFuncs, SetKeyValue, Startup, then Process once per frame. */
int gm_run(FILE *log);
/* Called by the Java side (gm_java.c). */
int gm_os_info(void);
void gm_enumerate_gamepads(void);
void gm_request_exit(void);
void gm_defer_dialog(int id);
void gm_defer_http_failure(int id);
int gm_last_input_is_pad(void);        /* last device used was the controller */
int gm_safe_mode(void);               /* file switch/hmd/safe-mode */
int gm_gamepad_disabled(void);        /* file switch/hmd/no-gamepad */
