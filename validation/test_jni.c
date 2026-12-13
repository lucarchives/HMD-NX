/* Host test of gm_jni.c: slot indices against the JNI specification,
 * argument decoding (va_list and jvalue[]), strings, arrays and frames. */
#include "gm_jni.h"
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
void diag_log(const char *fmt,...) { (void)fmt; }
static JVal last_args[8]; static int last_argc; static JMember *last;
JVal java_call(JMember *m,JObj *self,const JVal *a,int argc) {
    (void)self; last=m; last_argc=argc; memcpy(last_args,a,sizeof(JVal)*(argc<8?argc:8));
    JVal r={0};
    if (!strcmp(m->name,"twice")) r.i=a[0].i*2;
    if (!strcmp(m->name,"text")) r.l=jni_string("bonjour");
    if (!strcmp(m->name,"sum")) r.d=a[0].f+a[1].d+(double)a[2].j;
    return r;
}
JVal java_new(JMember *c,JObj *o,const JVal *a,int n) { (void)c; o->number=n ? a[0].d : 0; return (JVal){0}; }
void java_static_field_init(JMember *f) { if (!strcmp(f->name,"SDK_INT")) f->value.i=30; }
typedef const void *const *Env;
#define FN(i,T) ((T)(*(Env *)env)[i])
static int fails;
#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s\n",__LINE__,#c); ++fails; } } while (0)
int main(void) {
    void *env=jni_env();
    CHECK(gm_jni_check()==0);
    CHECK(FN(4,int(*)(void*))(env)==0x10006);                                         /* GetVersion */
    void *cls=FN(6,void*(*)(void*,const char*))(env,"com/yoyogames/runner/RunnerJNILib"); /* FindClass */
    CHECK(cls && cls==jni_class("com/yoyogames/runner/RunnerJNILib"));
    void *m=FN(113,void*(*)(void*,void*,const char*,const char*))(env,cls,"twice","(I)I"); /* GetStaticMethodID */
    CHECK(m);
    CHECK(FN(129,int(*)(void*,void*,void*,...))(env,cls,m,21)==42);                   /* CallStaticIntMethod */
    JVal a[3]={{0}}; a[0].i=5;
    CHECK(FN(131,int(*)(void*,void*,void*,const JVal*))(env,cls,m,a)==10);            /* CallStaticIntMethodA */
    void *ms=FN(113,void*(*)(void*,void*,const char*,const char*))(env,cls,"sum","(FDJ)D");
    double d=FN(138,double(*)(void*,void*,void*,...))(env,cls,ms,1.5f,2.25,(long long)4); /* CallStaticDoubleMethod */
    CHECK(d==7.75);
    jni_frame_begin();
    void *mt=FN(113,void*(*)(void*,void*,const char*,const char*))(env,cls,"text","()Ljava/lang/String;");
    void *s=FN(114,void*(*)(void*,void*,void*,...))(env,cls,mt);                       /* CallStaticObjectMethod */
    CHECK(!strcmp(FN(169,const char*(*)(void*,void*,void*))(env,s,NULL),"bonjour"));  /* GetStringUTFChars */
    CHECK(FN(164,int(*)(void*,void*))(env,s)==7);                                      /* GetStringLength */
    void *u=FN(167,void*(*)(void*,const char*))(env,"héllo");                          /* NewStringUTF */
    CHECK(FN(164,int(*)(void*,void*))(env,u)==5);
    const unsigned short *w=FN(165,const unsigned short*(*)(void*,void*,void*))(env,u,NULL);
    CHECK(w && w[1]==0xe9);
    void *g=FN(21,void*(*)(void*,void*))(env,u);                                       /* NewGlobalRef */
    void *arr=FN(182,void*(*)(void*,int))(env,3);                                      /* NewDoubleArray */
    double in[3]={1,2,3},out[3]={0};
    FN(214,void(*)(void*,void*,int,int,const double*))(env,arr,0,3,in);               /* SetDoubleArrayRegion 214 */
    FN(206,void(*)(void*,void*,int,int,double*))(env,arr,0,3,out);                    /* GetDoubleArrayRegion 206 */
    CHECK(out[2]==3 && FN(171,int(*)(void*,void*))(env,arr)==3);                       /* GetArrayLength */
    void *oa=FN(172,void*(*)(void*,int,void*,void*))(env,2,cls,NULL);                  /* NewObjectArray */
    FN(174,void(*)(void*,void*,int,void*))(env,oa,1,u);                                /* SetObjectArrayElement */
    CHECK(FN(173,void*(*)(void*,void*,int))(env,oa,1)==u);                             /* GetObjectArrayElement */
    unsigned before=gm_jni_live_objects();
    jni_frame_end();
    CHECK(gm_jni_live_objects()==before-3);   /* text, arr, oa freed; u kept by its global ref */
    CHECK(jni_text(g) && !strcmp(jni_text(g),"héllo"));
    FN(22,void(*)(void*,void*))(env,g);                                                /* DeleteGlobalRef */
    CHECK(gm_jni_live_objects()==before-4);
    void *bc=FN(6,void*(*)(void*,const char*))(env,"android/os/Build$VERSION");
    void *f=FN(144,void*(*)(void*,void*,const char*,const char*))(env,bc,"SDK_INT","I"); /* GetStaticFieldID */
    CHECK(FN(150,int(*)(void*,void*,void*))(env,bc,f)==30);                            /* GetStaticIntField */
    FN(159,void(*)(void*,void*,void*,int))(env,bc,f,31);                               /* SetStaticIntField */
    CHECK(FN(150,int(*)(void*,void*,void*))(env,bc,f)==31);
    void *dc=FN(6,void*(*)(void*,const char*))(env,"java/lang/Double");
    void *ctor=FN(33,void*(*)(void*,void*,const char*,const char*))(env,dc,"<init>","(D)V"); /* GetMethodID */
    JObj *box=FN(28,void*(*)(void*,void*,void*,...))(env,dc,ctor,6.5);                 /* NewObject */
    CHECK(box && box->number==6.5);
    char buf[64]={0}; long long cap=0;
    void *bb=FN(229,void*(*)(void*,void*,long long))(env,buf,64);                      /* NewDirectByteBuffer */
    CHECK(FN(230,void*(*)(void*,void*))(env,bb)==buf);
    cap=FN(231,long long(*)(void*,void*))(env,bb); CHECK(cap==64);
    void *vm=NULL; FN(219,int(*)(void*,void**))(env,&vm); CHECK(vm==jni_java_vm());     /* GetJavaVM */
    void *e2=NULL; ((int(*)(void*,void**,int))(*(Env *)vm)[6])(vm,&e2,0x10006); CHECK(e2==env); /* GetEnv */
    CHECK(FN(228,unsigned char(*)(void*))(env)==0);                                    /* ExceptionCheck */
    printf("JNI_TEST passed=%d\n",!fails);
    return fails!=0;
}
