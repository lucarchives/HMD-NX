/* Diagnostic: logs the game's calls to GameMaker built-in functions that
 * concern the controller. YYC code calls every built-in through
 * YYGML_CallLegacyFunction(self, other, result, argc, id, args), reached
 * through a GOT slot of libyoyo (JUMP_SLOT at 0x2e0e1f8, in a RW segment):
 * the slot is pointed at a wrapper that calls the original and logs the
 * function's name (the_functions table), its arguments and result.
 * Logged: gamepad_* and os_* calls anywhere, and every call made by the
 * game's "gamepad discovered" handler (gml_Object_o_input_Other_75). */
#ifdef __SWITCH__
#include <sys/stat.h>
#include "gm_trace.h"
#include "diag.h"
#include "gm_host.h"
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

enum {
    GOT_CALL_LEGACY=0x2e0e1f8, CALL_LEGACY=0x16f2f64,
    GOT_SET_CONNECTED=0x2e25e68, GOT_PAD_RESTART=0x2e25e70,
    SYM_THE_FUNCTIONS=0x2f8e100, SYM_THE_NUMB=0x2f8e108,
    INPUT_EVENT_START=0x110ee88, INPUT_EVENT_END=0x1112200,
    GOT_ON_SWITCH=0x2e0e268, ON_SWITCH=0x2519bc8, CHECK_SHOW_GAMEPAD=0x21c5304,
    GOT_HMD_INPUT_CREATE=0x2e11700, HMD_INPUT_CREATE=0x227db08,
    GOT_INPUT_CREATE=0x2e11910, INPUT_CREATE=0x22ec5f0,
    F_ARRAY_LENGTH=0x17e9778, F_ARRAY_GET=0x17e9860,
};
typedef struct { union { double real; int64_t i64; int32_t i32; void *ptr; }; uint32_t flags, kind; } RValue;
typedef RValue *(*CallLegacy)(void *,void *,RValue *,int,int,RValue **);

static uintptr_t base;
static CallLegacy original;
static const uint8_t *table;
static size_t stride;
static int numb, pointer_names;
static atomic_uint lines;
static atomic_ullong calls;
static void resolve_names(void);

static const char *fname(int id) {
    if (!table || id<0 || id>=numb) return "?";
    const uint8_t *e=table+(size_t)id*stride;
    if (pointer_names) { const char *p=*(const char *const *)e; return p ? p : "?"; }
    return (const char *)e;
}
static const char *n0(int id);
static int printable(const char *s) {
    if (!s || !*s) return 0;
    for (int i=0;i<40 && s[i];++i) if (s[i]<32 || s[i]>126) return 0;
    return 1;
}
static void value(char *out,size_t n,const RValue *v) {
    if (!v) { snprintf(out,n,"null"); return; }
    switch (v->kind&0xffffff) {
    case 0: snprintf(out,n,"%g",v->real); break;
    case 1: {
        const char *s=v->ptr ? *(const char *const *)v->ptr : NULL;
        snprintf(out,n,"\"%.48s\"",s ? s : ""); break;
    }
    case 2: snprintf(out,n,"[array]"); break;
    case 5: snprintf(out,n,"undefined"); break;
    case 6: snprintf(out,n,"{struct}"); break;
    case 7: snprintf(out,n,"%d",v->i32); break;
    case 10: snprintf(out,n,"%lld",(long long)v->i64); break;
    case 13: snprintf(out,n,"%s",v->real!=0 ? "true" : "false"); break;
    default: snprintf(out,n,"<kind %u>",v->kind&0xffffff);
    }
}
static RValue *traced(void *self,void *other,RValue *result,int argc,int id,RValue **args) {
    uintptr_t from=(uintptr_t)__builtin_return_address(0)-base;
    RValue *r=original(self,other,result,argc,id,args);
    atomic_fetch_add(&calls,1);
    if (!table && numb==0) resolve_names();
    int in_event=from>=INPUT_EVENT_START && from<INPUT_EVENT_END;
    /* Cheap filter: a byte per built-in, set once names are known. Each
     * built-in is logged at most 8 times with a 0/false result and 8 times
     * with another (every SD write stalls a frame). */
    static uint8_t want[4096], counted[2][4096];
    static int want_ready;
    if (!want_ready && table) {
        for (int i=0;i<numb && i<4096;++i) {
            const char *n=fname(i);
            want[i]=!strncmp(n,"gamepad_",8) || !strncmp(n,"os_",3) || !strncmp(n,"device_",7);
        }
        want_ready=1;
    }
    if (id<0 || id>=4096 || !(in_event || want[id])) return r;
    int lively=!(r && ((r->kind&0xffffff)==0 || (r->kind&0xffffff)==13) && r->real==0);
    /* gamepad_button_check*(pad,button): a call with a real button (not
     * -1, an unbound hotkey) is worth seeing even when false. */
    if (!lively && argc>=2 && args && args[1] && (args[1]->kind&0xffffff)==0 && args[1]->real>=0 && !strncmp(n0(id),"gamepad_button",14)) lively=1;
    if (counted[lively][id]>=8) return r;
    counted[lively][id]++;
    const char *n=fname(id);
    if (atomic_fetch_add(&lines,1)>=600) return r;
    char a[4][64]={{0}}, res[64];
    for (int i=0;i<argc && i<4;++i) value(a[i],sizeof a[i],args ? args[i] : NULL);
    value(res,sizeof res,r);
    diag_log("GML %s%s(%s%s%s%s%s%s%s) -> %s from=yoyo+0x%lx",in_event ? "[discovered] " : "",n,
             a[0],argc>1 ? "," : "",a[1],argc>2 ? "," : "",a[2],argc>3 ? "," : "",a[3],res,(unsigned long)from);
    return r;
}

static const char *n0(int id) { return fname(id); }
static uintptr_t table_sym;
/* The runner fills the_functions during Startup: resolved on first use. */
static void resolve_names(void) {
    table=*(const uint8_t *const *)(base+SYM_THE_FUNCTIONS);
    numb=*(const int *)(base+SYM_THE_NUMB);
    if (!table || numb<=0) { table=NULL; return; }
    /* RFunction: char name[64] + routine + argc + usage (80 bytes) in older
     * runners, {const char *name, routine, ...} in newer ones. */
    if (printable((const char *)table)) {
        static const size_t strides[]={80,72,88,96};
        for (size_t k=0;k<4 && !stride;++k)
            if (printable((const char *)table+strides[k]) && printable((const char *)table+2*strides[k])) stride=strides[k];
    } else if (printable(*(const char *const *)table)) {
        pointer_names=1;
        static const size_t strides[]={24,32,16,40};
        for (size_t k=0;k<4 && !stride;++k)
            if (printable(*(const char *const *)(table+strides[k])) && printable(*(const char *const *)(table+2*strides[k]))) stride=strides[k];
    }
    if (!stride) { table=NULL; numb=-1; diag_log("GML_TRACE names unknown"); }
    else diag_log("GML_TRACE functions=%d stride=%zu %s first=%s,%s",numb,stride,pointer_names ? "ptr" : "inline",fname(0),fname(1));
}
void gm_trace_report(void) {
    diag_log("GML_TRACE calls=%llu logged=%u",(unsigned long long)atomic_load(&calls),atomic_load(&lines));
}
/* GMGamePad::SetConnected(bool) posts "gamepad discovered"/"gamepad lost". */
static void (*orig_set_connected)(void *,int);
static void (*orig_restart)(void);
int gm_trace_pad_plug(int on);
/* Virtual plug: once the runner has the pad, touch only marks it
 * disconnected (the game gets "gamepad lost") and controller use marks it
 * connected again ("gamepad discovered"), on the same slot. Removing and
 * re-adding the device gave a new slot each time (0, 1, 2 ... essai 0.4.7). */
static void *the_pad;
static int pad_allowed=1;
int gm_trace_pad_plug(int on) {
    if (!the_pad || !orig_set_connected) return 0;
    pad_allowed=on;
    orig_set_connected(the_pad,on);
    return 1;
}
static void traced_set_connected(void *pad,int on) {
    static unsigned n;
    if (on&1) { the_pad=pad; if (!pad_allowed) return; }
    if (n++<20) diag_log("GAMEPAD_SET_CONNECTED pad=%p on=%d from=yoyo+0x%lx",pad,on&1,
                         (unsigned long)((uintptr_t)__builtin_return_address(0)-base));
    orig_set_connected(pad,on);
}
static void traced_restart(void) {
    static unsigned n;
    if (n++<10) diag_log("GAMEPAD_RESTART from=yoyo+0x%lx",(unsigned long)((uintptr_t)__builtin_return_address(0)-base));
    orig_restart();
}
/* The game's controller code (o_input and the scripts that pick button
 * sprites) only handles gamepads when gml_Script_on_switch() is true: on
 * Android it ignores them. on_switch is reached through a GOT slot; the
 * wrapper answers true only to those callers, so saves, online code and
 * everything else still see the Android answer. */
typedef RValue *(*Script)(void *,void *,RValue *,int,RValue **);
static Script orig_on_switch;
static const struct { uintptr_t lo, hi; const char *name; } input_code[]={
    {0x110ee88,0x1112104,"o_input_Other_75"},
    {0x110aabc,0x110ec94,"o_input_Step_1"},
    {0x23130c8,0x2313b3c,"joycon_is_split"},
    {0x21d2764,0x21d3a5c,"setup_gamepad_key_displays"},
    {0x21cec50,0x21d0638,"bs_set_gamepad_sprites"},
    {0x21c5304,0x21c9284,"check_show_gamepad"},
};
/* check_show_gamepad() turns the game's GAMEPAD_ACTIVE on when a pad is
 * used and off on a mouse/touch press; GAMEPAD_ACTIVE shows the cursor
 * (cursor_get_visible) and lets lists follow the selection
 * (ui_navigate_autoscroll). Its only caller is o_xbox_gamepad_init's Step,
 * an object Android never creates: it is run from o_input's Step (which
 * asks on_switch once a frame) while the controller is in use, and for a
 * few frames after a touch so that it turns the mode off again. */
static void run_check_show_gamepad(void *self,void *other) {
    static int was_pad, after;
    int pad=gm_last_input_is_pad();
    if (pad) after=10; else if (after>0) --after; else return;
    if (pad!=was_pad) { was_pad=pad; static unsigned n; if (n++<10) diag_log("CHECK_SHOW_GAMEPAD %s",pad ? "on" : "after touch"); }
    RValue res={0}, undef={0}; undef.kind=5;
    RValue *argv[1]={&undef};
    ((Script)(base+CHECK_SHOW_GAMEPAD))(self,other,&res,1,argv);
}
static RValue *switch_for_input(void *self,void *other,RValue *result,int argc,RValue **args) {
    uintptr_t from=(uintptr_t)__builtin_return_address(0)-base;
    RValue *r=orig_on_switch(self,other,result,argc,args);
    (void)run_check_show_gamepad;   /* essai 0.5.2: made navigation worse, off */
    if (gm_last_input_is_pad()) {
        static uintptr_t asked[32]; static unsigned nasked;
        int known=0;
        for (unsigned k=0;k<nasked;++k) if (asked[k]==from) known=1;
        if (!known && nasked<32) { asked[nasked++]=from; diag_log("ON_SWITCH asked from=yoyo+0x%lx (controller in use)",(unsigned long)from); }
    }
    for (size_t i=0;i<sizeof input_code/sizeof *input_code;++i) {
        if (from<input_code[i].lo || from>=input_code[i].hi) continue;
        /* Touch keeps the Android path, which handles it. So
         * only the "gamepad discovered" handler (i==0, it registers the
         * pad) always sees a Switch; the rest only while the controller
         * is the input in use (a touch switches back at once). */
        if (i!=0 && !gm_last_input_is_pad()) break;
        static uint8_t seen[8];
        if (!seen[i]) { seen[i]=1; diag_log("ON_SWITCH true for %s",input_code[i].name); }
        if (r) { if ((r->kind&0xffffff)!=13) r->kind=0; r->flags=0; r->real=1.0; }
        break;
    }
    return r;
}
/* The game's actions are built at startup by hmd_input_create and
 * input_create (keyboard, gamepad and mouse bindings as arguments): each
 * call is logged, arrays read through the runner's own array_length and
 * array_get built-ins, to learn which keys and buttons each action has. */
typedef void (*Builtin)(RValue *,void *,void *,int,RValue *);
static void value_deep(char *out,size_t n,RValue *v) {
    if (!v || (v->kind&0xffffff)!=2) { value(out,n,v); return; }
    RValue len={0}, a[2];
    ((Builtin)(base+F_ARRAY_LENGTH))(&len,NULL,NULL,1,v);
    int count=(len.kind&0xffffff)==0 ? (int)len.real : -1;
    size_t used=(size_t)snprintf(out,n,"[");
    for (int i=0;i<count && i<6 && used+24<n;++i) {
        RValue e={0};
        a[0]=*v; a[1].real=i; a[1].flags=0; a[1].kind=0;
        ((Builtin)(base+F_ARRAY_GET))(&e,NULL,NULL,2,a);
        char one[48]; value(one,sizeof one,&e);
        used+=(size_t)snprintf(out+used,n-used,"%s%s",i ? "," : "",one);
    }
    if (count>6 && used+6<n) used+=(size_t)snprintf(out+used,n-used,",..%d",count);
    if (used+2<n) snprintf(out+used,n-used,"]");
}
static Script orig_hmd_input_create, orig_input_create;
static void log_create(const char *who,int argc,RValue **args,uintptr_t from) {
    static unsigned n;
    if (n++>=160) return;
    char line[700]; size_t used=(size_t)snprintf(line,sizeof line,"INPUT_DEF %s from=yoyo+0x%lx",who,(unsigned long)from);
    for (int i=0;i<argc && i<10 && used+80<sizeof line;++i) {
        char v[140]; value_deep(v,sizeof v,args ? args[i] : NULL);
        used+=(size_t)snprintf(line+used,sizeof line-used," a%d=%s",i,v);
    }
    diag_log("%s",line);
}
static RValue *traced_hmd_input_create(void *self,void *other,RValue *result,int argc,RValue **args) {
    log_create("hmd_input_create",argc,args,(uintptr_t)__builtin_return_address(0)-base);
    return orig_hmd_input_create(self,other,result,argc,args);
}
/* Essai 0.4.10: every action is created with its keyboard key and an
 * undefined gamepad button (input_create argument 4, InputHandler's
 * gamepad/gamepad_default), so no button did anything. A Joy-Con button is
 * given to each action, through a copy of the argument list (the
 * undefined RValue may be the runner's shared g_undefinedRV).
 * GameMaker constants: gp_face1..4 = A B X Y on this pad (Android
 * BUTTON_A/B/X/Y), shoulders L R ZL ZR, select -, start +, sticks, D-pad. */
enum { GP_FACE1=32769, GP_FACE2, GP_FACE3, GP_FACE4, GP_SHOULDERL, GP_SHOULDERR, GP_SHOULDERLB, GP_SHOULDERRB,
       GP_SELECT, GP_START, GP_STICKL, GP_STICKR, GP_PADU, GP_PADD, GP_PADL, GP_PADR };
static const struct { const char *action; int button; } joycon_binds[]={
    {"cursor_press",GP_FACE1},     /* A: click / confirm */
    {"back",GP_FACE2},             /* B */
    {"gameplay_pause",GP_START},   /* + */
    {"speed_slow",GP_SHOULDERL},   /* L */
    {"speed_normal",GP_FACE4},     /* Y */
    {"speed_fast",GP_SHOULDERR},   /* R */
    {"c_dude_juice",GP_FACE3},     /* X */
    {"c_healthpot",GP_SHOULDERLB}, /* ZL */
    {"c_spores",GP_SHOULDERRB},    /* ZR */
    {"c_phone",GP_SELECT},         /* - */
    {"c_lightning",GP_STICKL},     /* left stick click */
    {"c_meteor",GP_STICKR},        /* right stick click */
    /* ui_up/down/left/right stay unbound: the D-pad drives the left stick
     * (gm_host.c), which the menus follow; a binding would step twice. */
};
static RValue *traced_input_create(void *self,void *other,RValue *result,int argc,RValue **args) {
    log_create("input_create",argc,args,(uintptr_t)__builtin_return_address(0)-base);
    if (argc>=5 && argc<=16 && args && args[0] && (args[0]->kind&0xffffff)==1 && args[0]->ptr &&
        args[4] && (args[4]->kind&0xffffff)==5) {
        const char *name=*(const char *const *)args[0]->ptr;
        for (size_t i=0;name && i<sizeof joycon_binds/sizeof *joycon_binds;++i) {
            if (strcmp(name,joycon_binds[i].action)) continue;
            RValue button={0}; button.real=joycon_binds[i].button; button.kind=0;
            RValue *copy[16];
            for (int k=0;k<argc;++k) copy[k]=args[k];
            copy[4]=&button;
            diag_log("INPUT_BIND %s -> gamepad %d",name,joycon_binds[i].button);
            return orig_input_create(self,other,result,argc,copy);
        }
    }
    return orig_input_create(self,other,result,argc,args);
}
static void hook(uintptr_t got,uintptr_t expect,Script *orig,void *fn,const char *name) {
    void **slot=(void **)(base+got);
    if ((uintptr_t)*slot!=base+expect) { diag_log("HOOK off %s: slot holds 0x%lx",name,(unsigned long)((uintptr_t)*slot-base)); return; }
    *orig=(Script)*slot; *slot=fn;
}
void gm_trace_install(uintptr_t module_base) {
    base=module_base; (void)table_sym;
    void **slot=(void **)(base+GOT_CALL_LEGACY);
    if ((uintptr_t)*slot!=base+CALL_LEGACY) { diag_log("GML_TRACE off: GOT slot holds 0x%lx",(unsigned long)((uintptr_t)*slot-base)); return; }
    diag_log("GML_TRACE installed");
    void **sc=(void **)(base+GOT_SET_CONNECTED), **rs=(void **)(base+GOT_PAD_RESTART);
    orig_set_connected=(void (*)(void *,int))*sc; *sc=(void *)traced_set_connected;
    orig_restart=(void (*)(void))*rs; *rs=(void *)traced_restart;
    void **os=(void **)(base+GOT_ON_SWITCH);
    if (gm_gamepad_disabled()) diag_log("ON_SWITCH hook off: no-gamepad");
    else if ((uintptr_t)*os==base+ON_SWITCH) { orig_on_switch=(Script)*os; *os=(void *)switch_for_input; diag_log("ON_SWITCH hook installed"); }
    else diag_log("ON_SWITCH hook off: slot holds 0x%lx",(unsigned long)((uintptr_t)*os-base));
    hook(GOT_HMD_INPUT_CREATE,HMD_INPUT_CREATE,&orig_hmd_input_create,(void *)traced_hmd_input_create,"hmd_input_create");
    hook(GOT_INPUT_CREATE,INPUT_CREATE,&orig_input_create,(void *)traced_input_create,"input_create");
    /* The built-in call trace (every GML built-in passes through it) is a
     * diagnostic: off unless switch/hmd/gml-trace exists (0.6.2). */
    struct stat st;
    if (stat("sdmc:/switch/hmd/gml-trace",&st)) { diag_log("GML_TRACE calls off (no gml-trace)"); return; }
    original=(CallLegacy)*slot;
    *slot=(void *)traced;
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
}
#endif
