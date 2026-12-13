#pragma once
/* Fake Java world for the GameMaker runner (libyoyo.so): a JNIEnv and a
 * JavaVM whose classes are answered in C (gm_java.c). No Java VM runs. */
#include <stdint.h>
#include <stddef.h>

typedef union { uint8_t z; int8_t b; uint16_t c; int16_t s; int32_t i; int64_t j; float f; double d; void *l; } JVal;

enum { K_CLASS='C', K_STRING='S', K_ARRAY='A', K_OBJECT='O', K_BUFFER='B' };
typedef struct JObj JObj;
struct JObj {
    uint32_t magic;
    char kind;
    char elem;              /* arrays: Z B C S I J F D or L */
    int32_t globals;        /* NewGlobalRef count */
    uint8_t local, dead;    /* still referenced by a local frame / DeleteLocalRef seen */
    const char *cls;        /* class name (internal form, a/b/C) */
    char *text;             /* strings: modified UTF-8 */
    uint16_t *wide;         /* strings: UTF-16 copy for GetStringChars */
    int32_t len;            /* arrays: element count; strings: UTF-16 length */
    void *data;             /* arrays: elements; buffers: address */
    int64_t capacity;       /* direct buffers */
    double number;          /* boxed java/lang/Double, Integer, Boolean */
    void *native;           /* objects: C state (AudioTrack...) */
};
typedef struct {
    const char *cls, *name, *sig;
    int is_static;
    JVal value;             /* fields: the stored value */
    unsigned logged;
} JMember;

void *jni_env(void);        /* this thread's JNIEnv* */
void *jni_java_vm(void);    /* JavaVM* */
/* Local frame around a call from the host into native code. */
void jni_frame_begin(void);
void jni_frame_end(void);

JObj *jni_class(const char *name);
JObj *jni_string(const char *utf8);
JObj *jni_object(const char *cls);
JObj *jni_boxed_double(double v);
JObj *jni_array(char elem,int32_t len);
const char *jni_text(const void *string);     /* NULL if not a string */
int jni_is(const void *p,char kind);

/* gm_java.c: the Java side. */
JVal java_call(JMember *m,JObj *self,const JVal *args,int argc);
JVal java_new(JMember *ctor,JObj *obj,const JVal *args,int argc);
void java_static_field_init(JMember *f);
int gm_jni_check(void);               /* every JNI slot filled */
unsigned gm_jni_live_objects(void);
void gm_java_report(void);            /* extension call totals, at exit */
