/* Runs the GameMaker runner (libyoyo.so) as com.bscotch.hmd's Java side
 * does on Android, from the order read in the APK's classes.dex:
 *   DemoGLSurfaceView:  initGLFuncs(1)
 *   DemoRenderer.onSurfaceCreated: SetKeyValue 0,1,2,3,4,5,8
 *   DemoRenderer.onDrawFrame: Startup(apk, files dir, package, sleep margin,
 *       dynamic assets) once, then Process(w, h, accel x/y/z, keypad,
 *       orientation, refresh rate) every frame; 0 means "exit".
 * The GL context is ours (EGL on Mesa, 1280x720, 8-bit stencil). Touch
 * goes to TouchEvent, the controller to the onGP* natives as an Android
 * gamepad named like a Nintendo Switch Pro Controller. */
#include "nx_prof.h"
#include "save_async.h"
#include "gm_host.h"
#include "nx_cores.h"
#include "gm_jni.h"
#include "guest_modules.h"
#include "port_threads.h"
#include "diag.h"
#include "gm_gl.h"
#include "gm_trace.h"
#include <math.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#ifdef __SWITCH__
#include <switch.h>
#include <EGL/egl.h>
#endif

#define NATIVE(name) "Java_com_yoyogames_runner_RunnerJNILib_" name
enum { WIDTH=1280, HEIGHT=720, PAD_ID=1 };

typedef void *Env;
typedef void *Cls;
static struct {
    int (*init_gl)(Env,Cls,int);
    void (*set_key)(Env,Cls,int,int,void *);
    void (*startup)(Env,Cls,void *,void *,void *,int,unsigned char);
    int (*process)(Env,Cls,int,int,float,float,float,int,int,float);
    int (*version_map)(Env,Cls,int,void *,void *,void *,void *,void *,void *,void *,void *,void *,void *,void *,unsigned char);
    void (*touch)(Env,Cls,int,int,float,float);
    void (*gp_added)(Env,Cls,int,void *,void *,int,int,int,int,int);
    void (*gp_removed)(Env,Cls,int);
    void (*key_event)(Env,Cls,int,int,int,int,int);
    void (*mouse_move)(Env,Cls,float,float);
    void (*mouse_wheel)(Env,Cls,float);
    void (*gp_key_down)(Env,Cls,int,int);
    void (*gp_key_up)(Env,Cls,int,int);
    void (*gp_axis)(Env,Cls,int,int,float);
    void (*gp_hat)(Env,Cls,int,int,float,float);
    void (*http_string)(Env,Cls,void *,int,int);
    void (*pause)(Env,Cls,int);
    void (*resume)(Env,Cls,int);
    int (*ds_map_new)(Env,Cls,void *,void *,void *);
    void (*ds_map_add_string)(Env,Cls,int,void *,void *);
    void (*async_social)(Env,Cls,int,int);
} gm;
static void *runner_class;
static FILE *trace;
static atomic_int exit_requested;
void gm_request_exit(void) { atomic_store(&exit_requested,1); }

/* ---- calls deferred to the end of the frame ------------------------ */
enum { D_HTTP=1, D_DIALOG=2 };
static struct { int kind, id; } deferred[32];
static atomic_uint deferred_count;
static void defer(int kind,int id) {
    unsigned n=atomic_fetch_add(&deferred_count,1);
    if (n<sizeof deferred/sizeof *deferred) { deferred[n].kind=kind; deferred[n].id=id; }
}
void gm_defer_http_failure(int id) { defer(D_HTTP,id); }
void gm_defer_dialog(int id) { defer(D_DIALOG,id); }
static void run_deferred(void) {
    unsigned n=atomic_exchange(&deferred_count,0);
    if (n>sizeof deferred/sizeof *deferred) n=sizeof deferred/sizeof *deferred;
    for (unsigned i=0;i<n;++i) {
        if (deferred[i].kind==D_HTTP && gm.http_string)
            gm.http_string(jni_env(),runner_class,jni_string(""),404,deferred[i].id);
    }
}

/* ---- the game's AndroidInputs extension ------------------------------
 * com.bscotch.hmd.AndroidInputs (classes.dex) tells the game which input
 * is in use: it starts on touch, onTouchEvent switches back to "touch" and
 * onGenericMotionEvent (mouse, but also a gamepad's sticks and D-pad) to
 * "mouse", each time posting an Async Social event (70) whose map is
 * {type: android_input_detected, input_type: touch|mouse}. The game reads
 * android_main_input_is_touch() and stays in touch mode until it gets that
 * event: without it the controller was ignored (essai 0.2.0). */
/* Essai 0.2.0 (50 min joués au tactile): android_main_input_is_touch
 * answered null, so the game ran in its "mouse" mode and took touches as
 * clicks. Answering 1 (touch mode, 0.3.0 to 0.4.4) made it receive
 * touches (device_mouse_check_button true) but react to nothing. The
 * extension answers null again (gm_java.c) and no input event 70 is posted. The last
 * device used (touch or controller) is still tracked: it decides whether
 * the game's controller code sees a Switch (gm_trace.c). */
static int last_input_pad;
int gm_last_input_is_pad(void) { return last_input_pad; }
static void set_main_input(int touch) {
    if (last_input_pad==!touch) return;
    last_input_pad=!touch;
    static unsigned logged;
    if (logged++<6) diag_log("INPUT_LAST %s",touch ? "touch" : "controller");
}

/* ---- Java helpers --------------------------------------------------- */
int gm_os_info(void) {
    if (!gm.version_map) return -1;
    void *e=jni_env();
    int map=gm.version_map(e,runner_class,30,jni_string("11"),jni_string("Nintendo Switch"),jni_string("nx"),
        jni_string("Nintendo"),jni_string("arm64-v8a"),jni_string(""),jni_string("unknown"),jni_string("nx"),
        jni_string(GM_VERSION_NAME),jni_string(""),jni_string(""),0);
    diag_log("OS_INFO version_map=%d",map);
    return map;
}
/* One Android gamepad, its axes in MotionRange order (X, Y, Z, RZ,
 * LTRIGGER, RTRIGGER) and one hat (the D-pad). The last argument is the
 * SDL-style button mask the runner builds its automatic mapping from:
 * A B X Y BACK GUIDE START LSTICK RSTICK LSHOULDER RSHOULDER (bits 0-10).
 * With 0 the mapping had only the D-pad and the axes, so no button worked. */
/* A file switch/hmd/safe-mode turns off everything added after essai
 * 0.2.0 (50 min played by touch): splash, thread placement, the GOT hooks
 * of gm_trace.c, the gamepad announce, the HOME lock and focus hooks, and
 * the CPU clock. To tell whether one of them stops the game's input. */
int gm_safe_mode(void) {
    static int safe=-1;
    if (safe<0) {
        struct stat st;
        safe=!stat("sdmc:" GM_HOME "/safe-mode",&st);
        if (safe) diag_log("SAFE_MODE on (0.2.0 behaviour)");
    }
    return safe;
}
/* A file switch/hmd/no-gamepad gives back the 0.4.2 behaviour: no pad
 * announced, the game's controller code left on its Android path. */
int gm_gamepad_disabled(void) {
    static int disabled=-1;
    if (disabled<0) {
        struct stat st;
        disabled=!stat("sdmc:" GM_HOME "/no-gamepad",&st) || gm_safe_mode();
        if (disabled) diag_log("GAMEPAD disabled by no-gamepad");
    }
    return disabled;
}
/* The controller is plugged in only while it is used, as a Bluetooth pad
 * that connects: the game ignored the touch screen as long as it had a
 * gamepad (essais 0.4.3-0.4.5; touch worked with none, 0.4.6 safe-mode).
 * The first button or stick move announces the pad (onGPDeviceAdded, the
 * game gets "gamepad discovered"); a touch removes it (onGPDeviceRemoved,
 * "gamepad lost"), which gives the game back its touch-only state. The
 * runner's EnumerateGamepadDevices has nothing to add. */
static int pad_present;
static u64 pad_held_at_unplug;
static int pointer_shown;
static u64 pad_held;
static float axes[6]={0,0,0,0,0,0};   /* triggers rest at 0 */
static float hat[2];
void gm_enumerate_gamepads(void) {}
static int pad_added;
static void pad_connect(void) {
    if (pad_present || !gm.gp_added || gm_gamepad_disabled()) return;
    if (pad_added && gm_trace_pad_plug(1)) {
        pad_present=1;
        pad_held=0; hat[0]=hat[1]=0;
        for (int i=0;i<6;++i) axes[i]=0;
        static unsigned logged;
        if (logged++<10) diag_log("GAMEPAD_PLUG on");
        return;
    }
    pad_added=1;
    gm.gp_added(jni_env(),runner_class,PAD_ID,jni_string("Pro Controller"),
                jni_string("057e2009"),0x2009,0x057e,6,1,0x7ff);
    pad_present=1;
    pad_held=0; hat[0]=hat[1]=0;
    for (int i=0;i<6;++i) axes[i]=0;
    static unsigned logged;
    if (logged++<10) diag_log("GAMEPAD_ADDED id=%d",PAD_ID);
}
static void pad_disconnect(void) {
    if (!pad_present) return;
    pad_present=0;
    if (gm_trace_pad_plug(0)) {
        static unsigned logged;
        if (logged++<10) diag_log("GAMEPAD_PLUG off");
        return;
    }
    if (!gm.gp_removed) return;
    gm.gp_removed(jni_env(),runner_class,PAD_ID);
    pad_added=0;
    static unsigned logged;
    if (logged++<10) diag_log("GAMEPAD_REMOVED id=%d",PAD_ID);
}

#ifdef __SWITCH__
static const struct { const char *lang, *country; } locales[]={
    [SetLanguage_JA]={"ja","JP"},[SetLanguage_ENUS]={"en","US"},[SetLanguage_FR]={"fr","FR"},
    [SetLanguage_DE]={"de","DE"},[SetLanguage_IT]={"it","IT"},[SetLanguage_ES]={"es","ES"},
    [SetLanguage_ZHCN]={"zh","CN"},[SetLanguage_KO]={"ko","KR"},[SetLanguage_NL]={"nl","NL"},
    [SetLanguage_PT]={"pt","PT"},[SetLanguage_RU]={"ru","RU"},[SetLanguage_ZHTW]={"zh","TW"},
    [SetLanguage_ENGB]={"en","GB"},[SetLanguage_FRCA]={"fr","CA"},[SetLanguage_ES419]={"es","MX"},
    [SetLanguage_ZHHANS]={"zh","CN"},[SetLanguage_ZHHANT]={"zh","TW"},[SetLanguage_PTBR]={"pt","BR"},
};
static void console_locale(const char **lang,const char **country) {
    *lang="en"; *country="US";
    u64 code=0; SetLanguage l;
    if (R_SUCCEEDED(setInitialize())) {
        if (R_SUCCEEDED(setGetSystemLanguage(&code)) && R_SUCCEEDED(setMakeLanguage(code,&l)) &&
            (unsigned)l<sizeof locales/sizeof *locales && locales[l].lang) {
            *lang=locales[l].lang; *country=locales[l].country;
        }
        setExit();
    }
}

/* ---- EGL ------------------------------------------------------------ */
static EGLDisplay display;
static EGLSurface surface;
static EGLContext context;
static int egl_start(void) {
    nwindowSetDimensions(nwindowGetDefault(),WIDTH,HEIGHT);
    display=eglGetDisplay(EGL_DEFAULT_DISPLAY);
    EGLint major=0,minor=0;
    if (!display || !eglInitialize(display,&major,&minor)) return 1;
    eglBindAPI(EGL_OPENGL_ES_API);
    /* uGUI-style masks need stencil; GameMaker's surfaces use depth. */
    const EGLint attr[]={EGL_RENDERABLE_TYPE,EGL_OPENGL_ES2_BIT,EGL_SURFACE_TYPE,EGL_WINDOW_BIT,
        EGL_RED_SIZE,8,EGL_GREEN_SIZE,8,EGL_BLUE_SIZE,8,EGL_ALPHA_SIZE,8,
        EGL_DEPTH_SIZE,24,EGL_STENCIL_SIZE,8,EGL_NONE};
    EGLConfig config; EGLint count=0;
    if (!eglChooseConfig(display,attr,&config,1,&count) || count<1) return 2;
    surface=eglCreateWindowSurface(display,config,(EGLNativeWindowType)nwindowGetDefault(),NULL);
    if (!surface) return 3;
    const EGLint ctx_attr[]={EGL_CONTEXT_CLIENT_VERSION,2,EGL_NONE};
    context=eglCreateContext(display,config,EGL_NO_CONTEXT,ctx_attr);
    if (!context) return 4;
    if (!eglMakeCurrent(display,surface,surface,context)) return 5;
    eglSwapInterval(display,1);
    diag_log("EGL_READY version=%d.%d size=%dx%d",major,minor,WIDTH,HEIGHT);
    return 0;
}
static void egl_stop(void) {
    if (!display) return;
    eglMakeCurrent(display,EGL_NO_SURFACE,EGL_NO_SURFACE,EGL_NO_CONTEXT);
    if (context) eglDestroyContext(display,context);
    if (surface) eglDestroySurface(display,surface);
    eglTerminate(display);
    display=NULL;
}

/* ---- input ---------------------------------------------------------- */
enum { TOUCH_DOWN=0, TOUCH_UP=1, TOUCH_MOVE=2, MAX_TOUCH=10 };
static struct { u32 id; float x,y; int live; } touches[MAX_TOUCH];
/* Controller pointer (essai 0.5.3: the game's own stick cursor is never
 * drawn on Android, and lists only scroll by dragging). The left stick and
 * D-pad move a pointer drawn over the game (gm_cursor_draw); A touches the
 * screen under it (held + moved: a drag), as finger 0; the
 * right stick is the mouse wheel, the runner's mouse following the
 * pointer. The other buttons stay gamepad buttons (input_create bindings). */
static float pointer_x=640, pointer_y=360;
static int pointer_down;
/* The game reads finger 0 only (device_mouse_check_button(0,...)): a
 * pointer on the last slot was never seen (essai 0.6.0, A did nothing).
 * The pointer is finger 0; a real finger lifts it first. */
enum { POINTER_SLOT=0 };
static void pointer_release(void);
static void pump_touch(void) {
    HidTouchScreenState st={0};
    if (!hidGetTouchScreenStates(&st,1)) return;
    int seen[MAX_TOUCH]={0};
    for (int i=0;i<st.count && i<16;++i) {
        const HidTouchState *t=&st.touches[i];
        int slot=-1, free_slot=-1;
        for (int k=0;k<MAX_TOUCH;++k) {
            if (touches[k].live && touches[k].id==t->finger_id) slot=k;
            else if (!touches[k].live && free_slot<0) free_slot=k;
        }
        float x=(float)t->x, y=(float)t->y;
        if (slot<0) {
            if (free_slot<0) continue;
            slot=free_slot;
            touches[slot].live=1; touches[slot].id=t->finger_id;
            touches[slot].x=x; touches[slot].y=y;
            set_main_input(1);
            pad_disconnect();
            pointer_shown=0;
            pointer_release();
            gm.touch(jni_env(),runner_class,TOUCH_DOWN,slot,x,y);
        } else if (touches[slot].x!=x || touches[slot].y!=y) {
            touches[slot].x=x; touches[slot].y=y;
            gm.touch(jni_env(),runner_class,TOUCH_MOVE,slot,x,y);
        }
        seen[slot]=1;
    }
    for (int k=0;k<MAX_TOUCH;++k)
        if (touches[k].live && !seen[k]) {
            touches[k].live=0;
            gm.touch(jni_env(),runner_class,TOUCH_UP,k,touches[k].x,touches[k].y);
        }
}
/* Android key codes by Switch label: A confirms, as Nintendo players expect.
 * ZL/ZR are the trigger axes 4 and 5, not buttons, as on Android pads. */
static const struct { u64 button; int key; } keys[]={
    {HidNpadButton_A,96},{HidNpadButton_B,97},{HidNpadButton_X,99},{HidNpadButton_Y,100},
    {HidNpadButton_L,102},{HidNpadButton_R,103},
    {HidNpadButton_StickL,106},{HidNpadButton_StickR,107},{HidNpadButton_Plus,108},{HidNpadButton_Minus,109},
};
static void pointer_touch(int type,float x,float y) {
    gm.touch(jni_env(),runner_class,type,POINTER_SLOT,x,y);
}
static void pointer_release(void) {
    if (pointer_down) { pointer_down=0; pointer_touch(TOUCH_UP,pointer_x,pointer_y); }
}
static float clampf(float v,float lo,float hi) { return v<lo ? lo : v>hi ? hi : v; }
static float stick(s32 v) {
    float f=v/32767.0f;
    if (fabsf(f)<0.12f) return 0;
    return f;
}
/* Pointer: left stick, D-pad, A, right stick (wheel). Runs before the gamepad part. */
static void pump_pointer(u64 held,u64 pressed,u64 released,HidAnalogStickState l,HidAnalogStickState r) {
    float lx=stick(l.x), ly=-stick(l.y), rx=stick(r.x), ry=-stick(r.y);
    int dx=(held & HidNpadButton_Left) ? -1 : (held & HidNpadButton_Right) ? 1 : 0;
    int dy=(held & HidNpadButton_Up) ? -1 : (held & HidNpadButton_Down) ? 1 : 0;
    int used=lx!=0 || ly!=0 || dx || dy || rx!=0 || ry!=0 || (pressed & HidNpadButton_A);
    if (used && !pointer_shown) { pointer_shown=1; pad_disconnect(); set_main_input(1); }
    if (!pointer_shown) return;
    /* left stick: speed grows with the push; D-pad: steady */
    float vx=lx*fabsf(lx)*18.0f+dx*5.0f, vy=ly*fabsf(ly)*18.0f+dy*5.0f;
    pointer_x=clampf(pointer_x+vx,0,1279); pointer_y=clampf(pointer_y+vy,0,719);
    if (pressed & HidNpadButton_A) {
        pad_disconnect(); set_main_input(1);
        pointer_down=1; pointer_touch(TOUCH_DOWN,pointer_x,pointer_y);
        static unsigned n; if (n++<6) diag_log("POINTER_TAP x=%.0f y=%.0f",pointer_x,pointer_y);
    } else if (pointer_down==1 && (released & HidNpadButton_A)) {
        pointer_down=0; pointer_touch(TOUCH_UP,pointer_x,pointer_y);
    } else if (pointer_down==1 && (vx!=0 || vy!=0)) {
        pointer_touch(TOUCH_MOVE,pointer_x,pointer_y);
    }
    /* the runner's mouse follows the pointer: lists test the wheel
     * against the mouse position */
    static float mx=-1, my=-1;
    if (gm.mouse_move && (mx!=pointer_x || my!=pointer_y)) { mx=pointer_x; my=pointer_y; gm.mouse_move(jni_env(),runner_class,mx,my); }
    /* right stick: mouse wheel, one notch every 12 frames at a light push
     * down to every 3 frames pushed fully (stick up = wheel up) */
    static int wheel_wait;
    if (ry!=0 && gm.mouse_wheel) {
        if (wheel_wait>0) --wheel_wait;
        else {
            gm.mouse_wheel(jni_env(),runner_class,ry<0 ? 1.0f : -1.0f);
            wheel_wait=3+(int)((1.0f-fabsf(ry))*10.0f);
            static unsigned n; if (n++<6) diag_log("POINTER_WHEEL %s",ry<0 ? "up" : "down");
        }
    } else wheel_wait=0;
}
int gm_pointer(float *x,float *y) { *x=pointer_x; *y=pointer_y; return pointer_shown; }

/* Gamepad buttons other than A and the D-pad (the pointer's). */
static const u64 POINTER_BUTTONS=HidNpadButton_A|HidNpadButton_Up|HidNpadButton_Down|HidNpadButton_Left|HidNpadButton_Right;
static u64 pointer_prev;
static void pump_pad(PadState *pad) {
    if (gm_gamepad_disabled()) return;   /* no pad: keys would crash the runner */
    u64 all=padGetButtons(pad);
    HidAnalogStickState l=padGetStickPos(pad,0), r=padGetStickPos(pad,1);
    pump_pointer(all,all & ~pointer_prev,pointer_prev & ~all,l,r);
    pointer_prev=all;
    u64 held=all & ~POINTER_BUTTONS & ~(u64)(HidNpadButton_StickLLeft|HidNpadButton_StickLUp|HidNpadButton_StickLRight|HidNpadButton_StickLDown|
                                             HidNpadButton_StickRLeft|HidNpadButton_StickRUp|HidNpadButton_StickRRight|HidNpadButton_StickRDown);
    if (!pad_present) {
        /* Plug the pad when one of its buttons is pressed; the held buttons
         * are sent next frame, once the runner has the device. */
        if (held & ~pad_held_at_unplug) { set_main_input(0); pad_connect(); }
        pad_held_at_unplug=held;
        return;
    }
    pad_held_at_unplug=0;
    u64 changed=held^pad_held;
    if (changed & held) set_main_input(0);
    for (size_t i=0;i<sizeof keys/sizeof *keys;++i) {
        if (keys[i].button==HidNpadButton_A) continue;
        if (!(changed & keys[i].button)) continue;
        static unsigned logged;
        if ((held & keys[i].button) && logged++<12) diag_log("PAD_KEY_DOWN key=%d",keys[i].key);
        if (held & keys[i].button) gm.gp_key_down(jni_env(),runner_class,PAD_ID,keys[i].key);
        else gm.gp_key_up(jni_env(),runner_class,PAD_ID,keys[i].key);
    }
    pad_held=held;
    /* sticks belong to the pointer: only the triggers are axes */
    float trig[2]={(held & HidNpadButton_ZL) ? 1.0f : 0.0f,(held & HidNpadButton_ZR) ? 1.0f : 0.0f};   /* -1 read as held (essai 0.5.2) */
    for (int i=4;i<6;++i)
        if (trig[i-4]!=axes[i]) { axes[i]=trig[i-4]; gm.gp_axis(jni_env(),runner_class,PAD_ID,i,axes[i]); }
}

static int *tex_numb;
static int preload_textures(void);
/* ---- frame timing ------------------------------------------------------ *
 * The log stays quiet while playing (no SD writes): 10-second windows are
 * kept in memory and written when the game ends. */
typedef struct { u32 frames, slow, very_slow; u32 proc_max, swap_max; u64 proc_sum, swap_sum, cpu_sum; u32 gpu_mhz, cpu_mhz; } PerfWindow;
/* CPU time of the game thread (0.6.3): process time minus this is time
 * the thread waited (GPU, vsync, locks), not game code. */
static u64 thread_ticks(void) {
    u64 t=0;
    if (R_FAILED(svcGetInfo(&t,InfoType_ThreadTickCount,CUR_THREAD_HANDLE,UINT64_MAX))) return 0;
    return t;
}
static u32 clock_mhz(int gpu);
static PerfWindow perf[720];          /* 2 hours */
static unsigned perf_used;
static u64 perf_start;
static void perf_frame(u64 proc_ticks,u64 swap_ticks,u64 cpu_ticks) {
    u64 now=armGetSystemTick();
    if (!perf_start) perf_start=now;
    unsigned w=(unsigned)(armTicksToNs(now-perf_start)/10000000000ull);
    if (w>=sizeof perf/sizeof *perf) return;
    if (w>=perf_used) perf_used=w+1;
    PerfWindow *p=perf+w;
    u32 pu=(u32)(armTicksToNs(proc_ticks)/1000), su=(u32)(armTicksToNs(swap_ticks)/1000);
    if (!p->frames) { p->gpu_mhz=clock_mhz(1); p->cpu_mhz=clock_mhz(0); }
    p->frames++; p->proc_sum+=pu; p->swap_sum+=su; p->cpu_sum+=armTicksToNs(cpu_ticks)/1000;
    if (pu>p->proc_max) p->proc_max=pu;
    if (su>p->swap_max) p->swap_max=su;
    if (pu+su>20000) p->slow++;
    if (pu+su>50000) p->very_slow++;
}
static void perf_report(void) {
    for (unsigned i=0;i<perf_used;++i) {
        PerfWindow *p=perf+i;
        if (!p->frames) { diag_log("PERF t=%us frames=0 (suspended)",i*10); continue; }
        diag_log("PERF t=%us fps=%.1f process_avg=%.1fms game_cpu=%.1fms wait=%.1fms process_max=%.1fms swap_avg=%.1fms over20ms=%u over50ms=%u cpu=%uMHz gpu=%uMHz",
                 i*10,p->frames/10.0,p->proc_sum/1000.0/p->frames,p->cpu_sum/1000.0/p->frames,
                 (p->proc_sum-(p->cpu_sum<p->proc_sum ? p->cpu_sum : p->proc_sum))/1000.0/p->frames,p->proc_max/1000.0,
                 p->swap_sum/1000.0/p->frames,p->slow,p->very_slow,p->cpu_mhz,p->gpu_mhz);
    }
}

/* ---- CPU clock -----------------------------------------------------------
 * The runner's game logic is one thread of YYC code; Android phones run it
 * on 2-3 GHz cores, the Switch at 1020 MHz. While playing the CPU runs at
 * 1785 MHz, the clock of the system's own boost mode; the console's clock
 * is restored at exit. A file switch/hmd/no-overclock turns this off. */
static ClkrstSession cpu_session, gpu_session, emc_session;
static int cpu_session_open, gpu_open, emc_open;
static u32 gpu_before, emc_before;
/* GPU and memory follow the CPU (0.6.2): the GPU at the highest clock the
 * system itself gives the current mode (768 MHz docked, 460.8 MHz
 * handheld), the memory at 1600 MHz (the docked clock; handheld games
 * run 1331 MHz by default). The previous rates come back at exit. */
static void other_clocks(void) {
    if (!gpu_open) {
        gpu_open=R_SUCCEEDED(clkrstOpenSession(&gpu_session,PcvModuleId_GPU,3)) ? 1 : -1;
        if (gpu_open==1) clkrstGetClockRate(&gpu_session,&gpu_before);
        emc_open=R_SUCCEEDED(clkrstOpenSession(&emc_session,PcvModuleId_EMC,3)) ? 1 : -1;
        if (emc_open==1) clkrstGetClockRate(&emc_session,&emc_before);
    }
    struct stat st;
    if (!stat("sdmc:" GM_HOME "/no-gpu-boost",&st)) return;
    int docked=appletGetOperationMode()==AppletOperationMode_Console;
    /* gpu-768: the docked clock in handheld too (more heat and battery). */
    u32 gpu_hz=(docked || !stat("sdmc:" GM_HOME "/gpu-768",&st)) ? 768000000 : 460800000, gn=0, en=0;
    Result rg=gpu_open==1 ? clkrstSetClockRate(&gpu_session,gpu_hz) : 0;
    Result re=emc_open==1 ? clkrstSetClockRate(&emc_session,1600000000) : 0;
    if (gpu_open==1) clkrstGetClockRate(&gpu_session,&gn);
    if (emc_open==1) clkrstGetClockRate(&emc_session,&en);
    static unsigned logged;
    if (logged++<8) diag_log("GPU_CLOCK docked=%d set=%u rc=0x%x now=%u (was %u) EMC rc=0x%x now=%u (was %u)",
                             docked,gpu_hz,rg,gn,gpu_before,re,en,emc_before);
}
/* Docking or undocking: the system applies its own GPU clock for the new
 * mode; ours follows it a few seconds later. */
static void clocks_follow_mode(void) {
    static int last=-1;
    int mode=appletGetOperationMode();
    if (last>=0 && mode!=last && cpu_session_open==1 && !gm_safe_mode()) other_clocks();
    last=mode;
}
static u32 clock_mhz(int gpu) {
    u32 hz=0;
    if (gpu ? gpu_open==1 : cpu_session_open==1) clkrstGetClockRate(gpu ? &gpu_session : &cpu_session,&hz);
    return hz/1000000;
}
static void cpu_clock(u32 hz) {
    if (!cpu_session_open) {
        struct stat st;
        if (!stat("sdmc:" GM_HOME "/no-overclock",&st)) { diag_log("CPU_CLOCK disabled by no-overclock"); cpu_session_open=-1; }
        else if (hosversionAtLeast(8,0,0) && R_SUCCEEDED(clkrstInitialize()) &&
                 R_SUCCEEDED(clkrstOpenSession(&cpu_session,PcvModuleId_CpuBus,3))) cpu_session_open=1;
        else { diag_log("CPU_CLOCK unavailable"); cpu_session_open=-1; }
    }
    if (cpu_session_open!=1 || gm_safe_mode()) return;
    Result rc=clkrstSetClockRate(&cpu_session,hz);
    u32 now=0; clkrstGetClockRate(&cpu_session,&now);
    static unsigned logged;
    if (logged++<8) diag_log("CPU_CLOCK set=%u rc=0x%x now=%u",hz,rc,now);
    other_clocks();
}
static void cpu_clock_restore(void) {
    if (cpu_session_open!=1) return;
    clkrstSetClockRate(&cpu_session,1020000000);
    clkrstCloseSession(&cpu_session);
    if (gpu_open==1) { if (gpu_before) clkrstSetClockRate(&gpu_session,gpu_before); clkrstCloseSession(&gpu_session); }
    if (emc_open==1) { if (emc_before) clkrstSetClockRate(&emc_session,emc_before); clkrstCloseSession(&emc_session); }
    gpu_open=emc_open=0;
    clkrstExit();
    cpu_session_open=0;
}

/* ---- HOME and closing ----------------------------------------------------
 * As RunnerActivity's onPause/onResume: Pause(0) when the game loses focus,
 * Resume(0) when it gets it back. Exit is locked so that closing the game
 * from HOME is a message, not a kill in the middle of a save. */
static int focused=1;
static void on_applet(AppletHookType hook,void *param) {
    (void)param;
    if (hook!=AppletHookType_OnFocusState) return;
    int in=appletGetFocusState()==AppletFocusState_InFocus;
    if (in==focused) return;
    focused=in;
    jni_frame_begin();
    if (in) { gm.resume(jni_env(),runner_class,0); cpu_clock(1785000000); }
    else { gm.pause(jni_env(),runner_class,0); }
    jni_frame_end();
    static unsigned logged;
    if (logged++<20) diag_log("APPLET_FOCUS %s",in ? "resume" : "pause");
}

/* ---- the runner's thread ---------------------------------------------- */
static int run_status=-1;
static void *game_thread(void *arg) {
    (void)arg;
    void *e=jni_env();
    jni_frame_begin();
    int rc=egl_start();
    if (rc) { diag_log("EGL_FAILED step=%d error=0x%x",rc,eglGetError()); jni_frame_end(); run_status=10+rc; return NULL; }
    if (!gm_safe_mode()) gm_splash(display,surface);
    diag_log("RUNNER_INIT_GL result=%d",gm.init_gl(e,runner_class,1));
    const char *lang,*country;
    console_locale(&lang,&country);
    mkdir("sdmc:" GM_HOME "/files",0777);
    mkdir("sdmc:" GM_HOME "/cache",0777);
    gm.set_key(e,runner_class,0,0,jni_string(""));                      /* isTablet */
    gm.set_key(e,runner_class,1,0,jni_string(GM_HOME "/cache"));         /* cache dir */
    gm.set_key(e,runner_class,2,0,jni_string(lang));                     /* language */
    gm.set_key(e,runner_class,3,236,jni_string(""));                     /* x dpi (6.2" 1280x720) */
    gm.set_key(e,runner_class,4,236,jni_string(""));                     /* y dpi */
    gm.set_key(e,runner_class,5,30,jni_string("11"));                    /* SDK_INT, RELEASE */
    gm.set_key(e,runner_class,8,0,jni_string(country));                  /* country */
    diag_log("RUNNER_KEYS language=%s country=%s",lang,country);
    jni_frame_end();
    fflush(trace);
    jni_frame_begin();
    diag_log("RUNNER_STARTUP_ENTER");
    diag_flush(trace);
    gm.startup(e,runner_class,jni_string(GM_HOME "/game.apk"),jni_string(GM_HOME "/files/"),
               jni_string(GM_PACKAGE),0,0);
    jni_frame_end();
    diag_mark(trace,"startup");
    fflush(trace);

    PadState pad;
    padConfigureInput(8,HidNpadStyleSet_NpadStandard);
    padInitializeAny(&pad);
    hidInitializeTouchScreen();
    unsigned frames=0, presented=0;
    int result=1;
    AppletHookCookie cookie;
    int safe=gm_safe_mode();
    if (!safe) { appletLockExit(); appletHook(&cookie,on_applet,NULL); }
    const char *why="loop";
    while (1) {
        if (!appletMainLoop()) { why="home_close"; break; }
        if (atomic_load(&exit_requested)) { why="game_end"; break; }
        padUpdate(&pad);
        u64 held=padGetButtons(&pad);
        if ((held & HidNpadButton_Plus) && (held & HidNpadButton_Minus)) { why="plus_minus"; break; }
        if (frames%300==0) clocks_follow_mode();
        jni_frame_begin();
        pump_touch();
        pump_pad(&pad);
        if (frames<3) { diag_log("RUNNER_PROCESS_ENTER n=%u",frames); diag_flush(trace); }
        u64 t0=armGetSystemTick(), c0=thread_ticks();
        nx_prof_active(1);
        result=gm.process(e,runner_class,WIDTH,HEIGHT,0.0f,0.0f,0.0f,0,0,60.0f);
        nx_prof_active(0);
        run_deferred();
        jni_frame_end();
        ++frames;
        u64 t1=armGetSystemTick(), c1=thread_ticks();
        {
            GmGlCounts gc; gm_gl_counts_take(&gc);
            static unsigned slow_logged;
            u64 ms=armTicksToNs(t1-t0)/1000000;
            if (frames>60 && ms>=50 && slow_logged<80) {
                ++slow_logged;
                diag_log("SLOW_FRAME n=%u ms=%llu cpu_ms=%llu uploads=%u kb=%u upload_ms=%llu shaders=%u links=%u shader_ms=%llu",
                         frames,(unsigned long long)ms,(unsigned long long)(armTicksToNs(c1-c0)/1000000),gc.uploads,gc.upload_kb,
                         gc.upload_us/1000,gc.compiles,gc.links,gc.shader_us/1000);
            }
            /* pages whose data is not in memory yet: tried again later */
            static int tries; static unsigned next_try=20;
            if (tries<4 && frames>=next_try && tex_numb && *tex_numb>0) {
                ++tries; next_try=frames+120;
                if (preload_textures()) tries=4;
            }
        }
        { float px,py; if (gm_pointer(&px,&py)) gm_cursor_draw(px,py,WIDTH,HEIGHT); }
        EGLBoolean ok=eglSwapBuffers(display,surface);
        if (frames>3) perf_frame(t1-t0,armGetSystemTick()-t1,c1-c0);
        if (ok) ++presented;
        diag_frame(frames,presented);
        if (frames<=3) { diag_log("RUNNER_PROCESS_RETURN n=%u result=%d swap=%u",frames,result,ok); diag_flush(trace); }
        if (frames==1) diag_mark(trace,"first_frame");
        if (frames==3) {
            appletSetCpuBoostMode(ApmCpuBoostMode_Normal);
            cpu_clock(1785000000);
            fflush(trace);   /* boot done: then quiet until exit */
        }
        if (result==0) { why="process_0"; break; }
        if (result==2) diag_log("RUNNER_PROCESS_RESTART frames=%u (not supported yet)",frames);
    }
    diag_log("RUNNER_EXIT reason=%s frames=%u",why,frames);
    sa_drain();   /* deferred saves reach the SD card before anything closes */
    /* As onPause before Android stops the app: the game's async saves run
     * on the runner's worker threads; give them time to finish writing. */
    if (focused) { jni_frame_begin(); gm.pause(e,runner_class,0); jni_frame_end(); }
    svcSleepThread(800000000ull);
    if (!safe) appletUnhook(&cookie);
    cpu_clock_restore();
    perf_report();
    nx_prof_report();
    gm_trace_report();
    diag_log("RUNNER_END frames=%u presented=%u objects=%u",frames,presented,gm_jni_live_objects());
    gm_java_report();
    egl_stop();
    run_status=presented ? 0 : 20;
    return NULL;
}
#endif

/* Maps libyoyo.so (its initializers run here) and finds the natives.
 * Runs on the runner's thread: Android code reads its stack guard at
 * tp+0x28, and only portCreate threads have that block (0.1 crashed in
 * libyoyo's initializers on the main thread, whose tpidr_el0 is 0). */
/* Texture pages (0.7.0). The runner creates a page's GL texture the first
 * time something on it is drawn: on this console that is an ASTC decode
 * of 0.2-0.5 s per 4096x4096 page (0.6.9 log), felt as stutters in the
 * first round. GR_Texture_Preload does nothing here (Graphics::
 * PreLoadTexture is an empty function in this runner, 0.6.8 log), so every
 * page whose data is in memory and whose GL texture is not made yet goes
 * through Graphics::PrefetchTexture, the runner's own creation path,
 * behind a loading bar. A file no-preload turns it off. */
static void *tex_textures;
static void (*tex_prefetch)(void *);
typedef struct { int pending, created, nodata, invalid; } TexScan;
static void **texture_entries(int *n) {
    *n=tex_numb ? *tex_numb : 0;
    return tex_textures ? *(void ***)((char *)tex_textures+8) : NULL;
}
/* Graphics Texture of page i when it can be made now, else NULL. */
static void *page_to_make(void **arr,int i,TexScan *s) {
    uint8_t *e=arr ? (uint8_t *)arr[i] : NULL;
    if (!e || !e[44]) { if (s) s->invalid++; return NULL; }
    uint8_t *t=*(uint8_t **)e;
    if (!t) { if (s) s->invalid++; return NULL; }
    if (*(int32_t *)(t+32)!=-1) { if (s) s->created++; return NULL; }
    if (!*(void **)(t+72)) { if (s) s->nodata++; return NULL; }
    if (s) s->pending++;
    return t;
}
/* Returns 1 when nothing is left to wait for. */
static int preload_textures(void) {
    struct stat st;
    if (!tex_numb || !tex_textures || !tex_prefetch || gm_safe_mode() || !stat("sdmc:" GM_HOME "/no-preload",&st)) { diag_log("TEX_PRELOAD off"); return 1; }
    int n; void **arr=texture_entries(&n);
    TexScan s={0};
    for (int i=0;i<n;++i) page_to_make(arr,i,&s);
    diag_log("TEX_PRELOAD scan pages=%d to_make=%d made=%d no_data=%d invalid=%d",n,s.pending,s.created,s.nodata,s.invalid);
    if (!s.pending) return !s.nodata;
    GmGlCounts c0; gm_gl_counts_take(&c0);
    u64 t=armGetSystemTick();
    int done=0;
    gm_progress_begin();
    gm_progress_draw(0,s.pending,WIDTH,HEIGHT); eglSwapBuffers(display,surface);
    for (int i=0;i<n;++i) {
        void *tex=page_to_make(arr,i,NULL);
        if (!tex) continue;
        tex_prefetch(tex);
        ++done;
        gm_progress_draw(done,s.pending,WIDTH,HEIGHT); eglSwapBuffers(display,surface);
    }
    gm_progress_end();
    GmGlCounts c; gm_gl_counts_take(&c);
    TexScan after={0};
    for (int i=0;i<n;++i) page_to_make(arr,i,&after);
    diag_log("TEX_PRELOAD made=%d uploads=%u kb=%u ms=%llu left=%d no_data=%d",done,c.uploads,c.upload_kb,
             (unsigned long long)(armTicksToNs(armGetSystemTick()-t)/1000000),after.pending,after.nodata);
    return !after.nodata;
}
static int prepare_runner(void) {
    FILE *log=trace;
    diag_log("RUNNER_MAP_ENTER");
    diag_flush(log);
    void *module=guest_module_open("libyoyo.so");
    if (!module) { diag_log("RUNNER_MAP_FAILED"); return 30; }
    uintptr_t base=guest_module_base(module);
    diag_start(log,base);   /* crash addresses as yoyo+offset from now on */
    diag_log("RUNNER_MAPPED base=0x%lx",(unsigned long)base);
    if (!gm_safe_mode()) gm_trace_install(base);   /* 0.4.1 diagnostic: controller built-ins */
    nx_prof_start(base,0x34f0000);   /* 0.6.4: where the game thread spends its time */
    tex_numb=(int *)guest_module_sym(module,"tex_numb");
    tex_textures=guest_module_sym(module,"tex_textures");
    tex_prefetch=(void (*)(void *))guest_module_sym(module,"_ZN8Graphics15PrefetchTextureEPv");
    if (gm_jni_check()) return 31;
    runner_class=jni_class("com/yoyogames/runner/RunnerJNILib");
#define FIND(field,name) do { *(void **)&gm.field=guest_module_sym(module,NATIVE(name)); \
        if (!gm.field) { diag_log("RUNNER_NATIVE_MISSING %s",name); return 32; } } while (0)
    FIND(init_gl,"initGLFuncs"); FIND(set_key,"SetKeyValue"); FIND(startup,"Startup");
    FIND(process,"Process"); FIND(version_map,"CreateVersionDSMap"); FIND(touch,"TouchEvent");
    FIND(gp_added,"onGPDeviceAdded"); FIND(gp_removed,"onGPDeviceRemoved"); FIND(key_event,"KeyEvent"); FIND(mouse_move,"MouseMoveEvent"); FIND(mouse_wheel,"MouseWheelEvent"); FIND(gp_key_down,"onGPKeyDown"); FIND(gp_key_up,"onGPKeyUp");
    FIND(gp_axis,"onGPNativeAxis"); FIND(gp_hat,"onGPNativeHat"); FIND(http_string,"HttpResultString");
    FIND(pause,"Pause"); FIND(resume,"Resume");
    FIND(ds_map_new,"jCreateDsMap"); FIND(ds_map_add_string,"DsMapAddString");
    FIND(async_social,"CreateAsynEventWithDSMap");
#undef FIND
    int (*on_load)(void *,void *)=(int (*)(void *,void *))guest_module_sym(module,"JNI_OnLoad");
    if (on_load) diag_log("RUNNER_JNI_ONLOAD version=0x%x",on_load(jni_java_vm(),NULL));
    else diag_log("RUNNER_JNI_ONLOAD absent");
    fflush(log);
    return 0;
}
#ifdef __SWITCH__
static void *runner_main(void *arg) {
    nx_cores_pin_game();
    int rc=prepare_runner();
    if (rc) { run_status=rc; return NULL; }
    return game_thread(arg);
}
#endif

int gm_run(FILE *log) {
    trace=log;
    /* Crash handler, watchdog and timed flushes before any guest code. */
    diag_start(log,0);
    fflush(log);
#ifdef __SWITCH__
    /* The runner gets its own thread: a bionic thread block (stack guard
     * at tp+0x28) and a large stack, as Android's GL thread has. */
    PortAttr attr; portAttrInit(&attr); portAttrStack(&attr,8u<<20);
    uintptr_t thread;
    if (portCreate(&thread,&attr,runner_main,NULL)) { fputs("RUNNER_THREAD_FAILED\n",log); return 33; }
    pthread_join((pthread_t)thread,NULL);
    fprintf(log,"RUNNER_STATUS %d\n",run_status);
    return run_status;
#else
    return prepare_runner();
#endif
}
