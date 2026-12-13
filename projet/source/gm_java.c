/* The Java side the GameMaker runner calls through JNI: RunnerJNILib's
 * static methods, android.os.Build, java.lang.Double, Context and
 * android.media.AudioTrack. Anything else answers zero/null and is logged
 * once (JAVA_UNHANDLED) so boot.log shows what the runner still expects.
 *
 * Extensions (CallExtensionFunction) are Java classes of the Android build
 * (Google Play services, sign-in, in-app updates, ownership verification,
 * input helpers). None runs here: every call returns null, as on a phone
 * where the extension class is absent. The license check is not answered
 * on the game's behalf. */
#include "gm_jni.h"
#include "gm_host.h"
#include "gm_audio.h"
#include "apk_assets.h"
#include "diag.h"
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define RUNNER "com/yoyogames/runner/RunnerJNILib"
static int is(const JMember *m,const char *cls,const char *name) { return !strcmp(m->cls,cls) && !strcmp(m->name,name); }
static JVal ret_i(int32_t v) { JVal r={0}; r.i=v; return r; }
static JVal ret_d(double v) { JVal r={0}; r.d=v; return r; }
static JVal ret_l(void *v) { JVal r={0}; r.l=v; return r; }

/* Values of static fields read by the runner (android.os.Build...). */
void java_static_field_init(JMember *f) {
    static const struct { const char *cls, *name, *text; } texts[]={
        {"android/os/Build","MODEL","Nintendo Switch"},{"android/os/Build","DEVICE","nx"},
        {"android/os/Build","MANUFACTURER","Nintendo"},{"android/os/Build","BRAND","Nintendo"},
        {"android/os/Build","PRODUCT","nx"},{"android/os/Build","BOARD","nx"},
        {"android/os/Build","HARDWARE","tegra"},{"android/os/Build","CPU_ABI","arm64-v8a"},
        {"android/os/Build","CPU_ABI2",""},{"android/os/Build","BOOTLOADER","unknown"},
        {"android/os/Build$VERSION","RELEASE","11"},{RUNNER,"ms_versionName",GM_VERSION_NAME},
    };
    for (size_t i=0;i<sizeof texts/sizeof *texts;++i)
        if (!strcmp(f->cls,texts[i].cls) && !strcmp(f->name,texts[i].name)) {
            JObj *s=jni_string(texts[i].text);
            if (s) { ++s->globals; f->value.l=s; }
            return;
        }
    if (!strcmp(f->cls,"android/os/Build$VERSION") && !strcmp(f->name,"SDK_INT")) f->value.i=30;
    diag_log("JAVA_FIELD %s.%s %s static=%d",f->cls,f->name,f->sig,f->is_static);
}

static void unhandled(JMember *m) {
    if (!m->logged++) diag_log("JAVA_UNHANDLED %s.%s%s static=%d",m->cls,m->name,m->sig,m->is_static);
}

/* ---- extensions ---------------------------------------------------- */
typedef struct { char key[96]; unsigned count; } ExtCall;
static ExtCall ext_calls[256];
static unsigned ext_used;
static JVal extension_call(const JVal *args,int argc) {
    const char *ext=jni_text(args[0].l), *fn=jni_text(args[1].l);
    int count=argc>2 ? args[2].i : 0;
    char key[96];
    snprintf(key,sizeof key,"%s.%s",ext ? ext : "?",fn ? fn : "?");
    unsigned i=0;
    while (i<ext_used && strcmp(ext_calls[i].key,key)) ++i;
    if (i==ext_used && ext_used<sizeof ext_calls/sizeof *ext_calls) { strcpy(ext_calls[ext_used].key,key); ++ext_used; }
    unsigned n=i<ext_used ? ++ext_calls[i].count : 0;
    /* AndroidInputs.android_main_input_is_touch answers null like every
     * other Java extension, as in essai 0.2.0 where touch worked: the game
     * then stays in its mouse mode and takes touches as clicks. */
    if (n<=2) {
        /* The first string or number argument helps reading the log. */
        char first[80]="";
        JObj *objs=argc>4 ? (JObj *)args[4].l : argc==4 ? (JObj *)args[3].l : NULL;
        JObj *nums=argc>4 ? (JObj *)args[3].l : NULL;
        if (objs && jni_is(objs,K_ARRAY) && objs->len>0 && jni_text(((void **)objs->data)[0]))
            snprintf(first,sizeof first," s0=\"%.60s\"",jni_text(((void **)objs->data)[0]));
        else if (nums && jni_is(nums,K_ARRAY) && nums->len>0 && nums->elem=='D')
            snprintf(first,sizeof first," d0=%g",((double *)nums->data)[0]);
        diag_log("EXTENSION_CALL %s argc=%d%s -> null (no Java extension)",key,count,first);
    }
    return ret_l(NULL);
}
void gm_java_report(void) {
    for (unsigned i=0;i<ext_used;++i) diag_log("EXTENSION_TOTAL %s calls=%u",ext_calls[i].key,ext_calls[i].count);
}

/* ---- RunnerJNILib -------------------------------------------------- */
static JVal runner(JMember *m,const JVal *a,int argc) {
    const char *n=m->name;
    if (!strcmp(n,"CallExtensionFunction")) return extension_call(a,argc);
    if (!strcmp(n,"OsGetInfo")) return ret_i(gm_os_info());
    if (!strcmp(n,"GetUDID")) return ret_l(jni_string("00000000nx000hmd"));
    if (!strcmp(n,"GetAssetManager")) {
        /* Not a JObj: AAssetManager_fromJava (apk_assets.c) recognizes it,
         * and NewGlobalRef/DeleteLocalRef leave unknown pointers alone. */
        return ret_l(apk_asset_manager());
    }
    if (!strcmp(n,"GetDefaultFrameBuffer")) return ret_i(0);
    if (!strcmp(n,"UsingGL2")) return ret_i(1);
    if (!strcmp(n,"GLSupportsASTC")) return ret_i(1);   /* gm_gl.c */
    if (!strcmp(n,"HasVsyncHandler")) return ret_i(0);
    if (!strcmp(n,"WaitForVsync")) return ret_i(0);
    if (!strcmp(n,"isNetworkConnected")) return ret_i(0);
    if (!strcmp(n,"CheckPermission")) return ret_i(0);          /* PERMISSION_GRANTED */
    if (!strcmp(n,"DynamicAssetExists")) return ret_i(0);
    if (!strcmp(n,"EnumerateGamepadDevices")) { gm_enumerate_gamepads(); return ret_i(0); }
    if (!strcmp(n,"ExitApplication")) { diag_log("JAVA_EXIT_APPLICATION"); gm_request_exit(); return ret_i(0); }
    if (!strcmp(n,"ShowMessage") || !strcmp(n,"ShowMessageAsync") || !strcmp(n,"OpenURL")) {
        diag_log("JAVA_%s \"%.200s\"",n,jni_text(a[0].l) ? jni_text(a[0].l) : "");
        if (!strcmp(n,"ShowMessageAsync")) gm_defer_dialog(argc>1 ? a[1].i : 0);
        return ret_i(0);
    }
    if (!strcmp(n,"ShowQuestion")) return ret_i(0);
    if (!strcmp(n,"ShowQuestionAsync") || !strcmp(n,"InputStringAsync") || !strcmp(n,"ShowLogin")) {
        diag_log("JAVA_%s (answered: cancelled)",n);
        return ret_i(0);
    }
    if (!strcmp(n,"InputString") || !strcmp(n,"clipboardGetText")) return ret_l(jni_string(""));
    if (!strcmp(n,"clipboardHasText") || !strcmp(n,"VirtualKeyboardGetStatus")) return ret_i(0);
    if (!strcmp(n,"VirtualKeyboardGetHeight")) return ret_i(0);
    if (!strcmp(n,"HttpGet") || !strcmp(n,"HttpPost") || !strcmp(n,"HttpRequest")) {
        int id=!strcmp(n,"HttpRequest") ? a[5].i : !strcmp(n,"HttpPost") ? a[3].i : a[2].i;
        diag_log("JAVA_HTTP %s \"%.120s\" id=%d -> offline",n,jni_text(a[0].l) ? jni_text(a[0].l) : "",id);
        gm_defer_http_failure(id);
        return ret_i(0);
    }
    if (!strcmp(n,"EnumerateCertificates")) return ret_l(NULL);
    if (!strncmp(n,"Video",5)) return !strcmp(m->sig+strlen(m->sig)-1,"D") ? ret_d(0) : ret_i(0);
    if (!strncmp(n,"Push",4)) return ret_i(-1);
    /* No effect on the Switch. */
    static const char *const quiet[]={"AcquireMulticastLock","ReleaseMulticastLock","ClearGamepads",
        "DumpUsedMemory","LeaveRating","MoveTaskToBack","OnKeyboardStringSet","RequestPermission",
        "RestrictOrientation","SetThreadPriority","VirtualKeyboardToggle","clipboardSetText",
        "cloudStringSave","cloudSynchronise","powersaveEnable","setSystemUIVisibilityFlags"};
    for (size_t i=0;i<sizeof quiet/sizeof *quiet;++i)
        if (!strcmp(n,quiet[i])) { if (!m->logged++) diag_log("JAVA_IGNORED %s",n); return ret_i(0); }
    unhandled(m);
    return ret_i(0);
}

JVal java_new(JMember *ctor,JObj *o,const JVal *a,int argc) {
    (void)argc;
    if (!ctor || !o) return (JVal){0};
    if (!strcmp(o->cls,"java/lang/Double") && ctor->sig[1]=='D') o->number=a[0].d;
    else if (!strcmp(o->cls,"android/media/AudioTrack") && !strcmp(ctor->sig,"(IIIIII)V"))
        o->native=gm_audio_track_new(a[1].i,a[2].i,a[3].i,a[4].i);
    else unhandled(ctor);
    return (JVal){0};
}

JVal java_call(JMember *m,JObj *self,const JVal *a,int argc) {
    if (!strcmp(m->cls,RUNNER) && m->is_static) return runner(m,a,argc);
    if (!strcmp(m->cls,"android/media/AudioTrack")) {
        if (is(m,"android/media/AudioTrack","getMinBufferSize")) return ret_i(gm_audio_min_buffer(a[0].i,a[1].i,a[2].i));
        void *t=self ? self->native : NULL;
        if (!strcmp(m->name,"write")) {
            JObj *arr=a[0].l;
            if (!t || !jni_is(arr,K_ARRAY)) return ret_i(-3);
            int32_t off=a[1].i, len=a[2].i;
            if (off<0 || len<0 || off>arr->len-len) return ret_i(-2);
            return ret_i(gm_audio_track_write(t,(const uint8_t *)arr->data+off,len));
        }
        if (!strcmp(m->name,"play")) { gm_audio_track_play(t); return ret_i(0); }
        if (!strcmp(m->name,"stop") || !strcmp(m->name,"pause")) { gm_audio_track_stop(t); return ret_i(0); }
        if (!strcmp(m->name,"release")) { gm_audio_track_release(t); if (self) self->native=NULL; return ret_i(0); }
        if (!strcmp(m->name,"flush")) return ret_i(0);
        if (!strcmp(m->name,"getState")) return ret_i(t ? 1 : 0);        /* STATE_INITIALIZED */
        if (!strcmp(m->name,"getPlayState")) return ret_i(3);            /* PLAYSTATE_PLAYING */
        if (!strcmp(m->name,"getSampleRate")) return ret_i(gm_audio_rate(t));
    }
    if (!strcmp(m->cls,"java/lang/Double")) {
        if (!strcmp(m->name,"doubleValue")) return ret_d(self ? self->number : 0);
        if (!strcmp(m->name,"valueOf")) return ret_l(jni_boxed_double(a[0].d));
    }
    if (!strcmp(m->name,"toString")) {
        if (self && self->kind==K_STRING) return ret_l(self);
        if (self && !strcmp(self->cls,"java/lang/Double")) {
            char text[40]; snprintf(text,sizeof text,"%.17g",self->number);
            return ret_l(jni_string(text));
        }
        return ret_l(jni_string(self ? self->cls : "null"));
    }
    if (!strcmp(m->name,"length") && self && self->kind==K_STRING) return ret_i(self->len);
    if (!strcmp(m->name,"getPackageManager")) return ret_l(jni_object("android/content/pm/PackageManager"));
    if (!strcmp(m->name,"getPackageName")) return ret_l(jni_string(GM_PACKAGE));
    if (!strcmp(m->name,"hasSystemFeature")) {
        unhandled(m);
        return ret_i(0);
    }
    (void)argc;
    unhandled(m);
    return (JVal){0};
}
