/* JNIEnv / JavaVM for the GameMaker runner. Every JNI entry
 * points (JNI 9: 234 slots) is implemented over a small object model (gm_jni.h). Calls to
 * Java methods go to java_call (gm_java.c); unknown ones return zero and
 * are logged once. Locals made while the host calls into native code are
 * freed when that call returns (jni_frame_end). */
#include "gm_jni.h"
#include "diag.h"
#include <pthread.h>
#include <stdarg.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>

#define MAGIC 0x4a4f424au   /* "JOBJ" */

/* ---- objects ------------------------------------------------------ */
static _Thread_local struct { JObj **items; size_t count, cap; int depth; } frame;
static atomic_uint live_objects;

static void destroy(JObj *o) {
    if (!o || o->magic!=MAGIC || o->kind==K_CLASS) return;
    o->magic=0;
    free(o->text); free(o->wide);
    if (o->kind==K_ARRAY) free(o->data);
    free(o);
    atomic_fetch_sub(&live_objects,1);
}
static JObj *make(char kind,const char *cls) {
    JObj *o=calloc(1,sizeof *o);
    if (!o) { diag_log("JNI_OUT_OF_MEMORY kind=%c",kind); return NULL; }
    o->magic=MAGIC; o->kind=kind; o->cls=cls; o->local=1;
    atomic_fetch_add(&live_objects,1);
    if (frame.depth) {
        if (frame.count==frame.cap) {
            size_t cap=frame.cap ? frame.cap*2 : 64;
            JObj **grown=realloc(frame.items,cap*sizeof *grown);
            if (grown) { frame.items=grown; frame.cap=cap; }
        }
        if (frame.count<frame.cap) frame.items[frame.count++]=o;
        else o->local=0;    /* cannot track it: let DeleteLocalRef free it */
    } else o->local=0;      /* outside a host call: freed by DeleteLocalRef */
    return o;
}
static JObj *obj(const void *p) {
    JObj *o=(JObj *)p;
    return o && o->magic==MAGIC ? o : NULL;
}
int jni_is(const void *p,char kind) { JObj *o=obj(p); return o && o->kind==kind; }
void jni_frame_begin(void) { ++frame.depth; }
void jni_frame_end(void) {
    if (!frame.depth || --frame.depth) return;
    for (size_t i=0;i<frame.count;++i) {
        JObj *o=frame.items[i];
        if (o->magic!=MAGIC) continue;
        o->local=0;
        if (o->globals<=0) destroy(o);
    }
    frame.count=0;
}

/* Classes are interned and never freed. */
static pthread_mutex_t intern_lock=PTHREAD_MUTEX_INITIALIZER;
enum { MAX_CLASSES=128, MAX_MEMBERS=1024 };
static JObj classes[MAX_CLASSES];
static unsigned class_count;
JObj *jni_class(const char *name) {
    if (!name) return NULL;
    pthread_mutex_lock(&intern_lock);
    JObj *found=NULL;
    for (unsigned i=0;i<class_count && !found;++i) if (!strcmp(classes[i].cls,name)) found=classes+i;
    if (!found && class_count<MAX_CLASSES) {
        found=classes+class_count++;
        *found=(JObj){.magic=MAGIC,.kind=K_CLASS,.globals=1,.cls=strdup(name)};
        diag_log("JNI_CLASS %s",name);
    }
    pthread_mutex_unlock(&intern_lock);
    return found;
}
static JMember members[MAX_MEMBERS];
static unsigned member_count;
static JMember *member(const char *cls,const char *name,const char *sig,int is_static,int field) {
    if (!cls || !name || !sig) return NULL;
    pthread_mutex_lock(&intern_lock);
    JMember *found=NULL;
    for (unsigned i=0;i<member_count && !found;++i) {
        JMember *m=members+i;
        if (m->is_static==is_static && !strcmp(m->cls,cls) && !strcmp(m->name,name) && !strcmp(m->sig,sig)) found=m;
    }
    int added=0;
    if (!found && member_count<MAX_MEMBERS) {
        found=members+member_count++;
        *found=(JMember){.cls=cls,.name=strdup(name),.sig=strdup(sig),.is_static=is_static};
        added=1;
    }
    pthread_mutex_unlock(&intern_lock);
    if (added && field) java_static_field_init(found);
    if (!found) diag_log("JNI_MEMBER_TABLE_FULL %s.%s",cls,name);
    return found;
}

/* ---- strings ------------------------------------------------------ */
static int32_t utf16_length(const char *s) {
    int32_t n=0;
    for (const unsigned char *p=(const unsigned char *)s;*p;) {
        if (*p<0x80) p+=1; else if ((*p>>5)==6) p+=2; else if ((*p>>4)==14) p+=3; else { p+=4; ++n; }
        ++n;
    }
    return n;
}
static uint16_t *to_utf16(const char *s,int32_t n) {
    uint16_t *w=malloc(((size_t)n+1)*2);
    if (!w) return NULL;
    int32_t k=0;
    for (const unsigned char *p=(const unsigned char *)s;*p && k<n;) {
        uint32_t c;
        if (*p<0x80) c=*p++;
        else if ((*p>>5)==6 && p[1]) { c=((p[0]&0x1f)<<6)|(p[1]&0x3f); p+=2; }
        else if ((*p>>4)==14 && p[1] && p[2]) { c=((p[0]&0x0f)<<12)|((p[1]&0x3f)<<6)|(p[2]&0x3f); p+=3; }
        else if (p[1] && p[2] && p[3]) { c=((p[0]&0x07)<<18)|((p[1]&0x3f)<<12)|((p[2]&0x3f)<<6)|(p[3]&0x3f); p+=4; }
        else break;
        if (c>=0x10000 && k+1<n) { c-=0x10000; w[k++]=(uint16_t)(0xd800|(c>>10)); w[k++]=(uint16_t)(0xdc00|(c&0x3ff)); }
        else w[k++]=(uint16_t)c;
    }
    w[k]=0;
    return w;
}
static char *from_utf16(const uint16_t *w,int32_t n) {
    char *s=malloc((size_t)n*3+1), *o=s;
    if (!s) return NULL;
    for (int32_t i=0;i<n;++i) {
        uint32_t c=w[i];
        if (c<0x80) *o++=(char)c;
        else if (c<0x800) { *o++=(char)(0xc0|(c>>6)); *o++=(char)(0x80|(c&0x3f)); }
        else { *o++=(char)(0xe0|(c>>12)); *o++=(char)(0x80|((c>>6)&0x3f)); *o++=(char)(0x80|(c&0x3f)); }
    }
    *o=0;
    return s;
}
JObj *jni_string(const char *utf8) {
    JObj *o=make(K_STRING,"java/lang/String");
    if (!o) return NULL;
    o->text=strdup(utf8 ? utf8 : "");
    o->len=utf16_length(o->text);
    return o;
}
const char *jni_text(const void *p) { JObj *o=obj(p); return o && o->kind==K_STRING ? o->text : NULL; }
JObj *jni_object(const char *cls) { return make(K_OBJECT,cls); }
JObj *jni_boxed_double(double v) { JObj *o=make(K_OBJECT,"java/lang/Double"); if (o) o->number=v; return o; }
static size_t elem_size(char t) { return t=='Z'||t=='B' ? 1 : t=='C'||t=='S' ? 2 : t=='I'||t=='F' ? 4 : 8; }
JObj *jni_array(char elem,int32_t len) {
    if (len<0) return NULL;
    JObj *o=make(K_ARRAY,"[");
    if (!o) return NULL;
    o->elem=elem; o->len=len;
    o->data=calloc(len ? (size_t)len : 1,elem_size(elem));
    if (!o->data) { destroy(o); return NULL; }
    return o;
}

/* ---- argument decoding -------------------------------------------- */
/* Fills args from a va_list following the method's signature. */
static int decode_v(const char *sig,va_list ap,JVal *args,int cap) {
    int n=0;
    if (!sig || *sig!='(') return 0;
    for (const char *p=sig+1;*p && *p!=')' && n<cap;++p,++n) {
        char t=*p;
        if (t=='[') { while (*p=='[') ++p; if (*p=='L') while (*p && *p!=';') ++p; args[n].l=va_arg(ap,void *); continue; }
        if (t=='L') { while (*p && *p!=';') ++p; args[n].l=va_arg(ap,void *); continue; }
        switch (t) {
        case 'J': args[n].j=va_arg(ap,int64_t); break;
        case 'F': args[n].f=(float)va_arg(ap,double); break;
        case 'D': args[n].d=va_arg(ap,double); break;
        default:  args[n].j=0; args[n].i=va_arg(ap,int); break;
        }
    }
    return n;
}
static int count_args(const char *sig) {
    int n=0;
    if (!sig || *sig!='(') return 0;
    for (const char *p=sig+1;*p && *p!=')';++p,++n) {
        while (*p=='[') ++p;
        if (*p=='L') while (*p && *p!=';') ++p;
    }
    return n;
}
enum { MAX_ARGS=16 };
static JVal invoke(JMember *m,void *self,JVal *args,int argc) {
    if (!m) return (JVal){0};
    return java_call(m,obj(self),args,argc);
}
static JVal invoke_v(void *method,void *self,va_list ap) {
    JMember *m=method; JVal args[MAX_ARGS]={0};
    int n=m ? decode_v(m->sig,ap,args,MAX_ARGS) : 0;
    return invoke(m,self,args,n);
}
static JVal invoke_a(void *method,void *self,const JVal *in) {
    JMember *m=method; JVal args[MAX_ARGS]={0};
    int n=m ? count_args(m->sig) : 0;
    if (n>MAX_ARGS) n=MAX_ARGS;
    if (in) memcpy(args,in,(size_t)n*sizeof *args);
    return invoke(m,self,args,n);
}

/* ---- env functions ------------------------------------------------- */
typedef void *E;
static int GetVersion(E e) { (void)e; return 0x10006; }
static void *DefineClass(E e,const char *n,void *l,const void *b,int s) { (void)e; (void)l; (void)b; (void)s; return jni_class(n); }
static void *FindClass(E e,const char *n) {
    (void)e;
    if (!n) return NULL;
    /* "Lcom/x/Y;" and "com.x.Y" forms are accepted too. */
    char buf[256]; size_t k=0;
    for (const char *p=n;*p && k+1<sizeof buf;++p) {
        if (p==n && *p=='L' && strchr(n,';')) continue;
        if (*p==';') break;
        buf[k++]=*p=='.' ? '/' : *p;
    }
    buf[k]=0;
    return jni_class(buf);
}
static void *FromReflected(E e,void *m) { (void)e; return m; }
static void *ToReflected(E e,void *c,void *m,unsigned char s) { (void)e; (void)c; (void)s; return m; }
static void *GetSuperclass(E e,void *c) { (void)e; (void)c; return jni_class("java/lang/Object"); }
static unsigned char IsAssignableFrom(E e,void *a,void *b) { (void)e; return a==b || (obj(b) && !strcmp(obj(b)->cls,"java/lang/Object")); }
static int Throw(E e,void *t) { (void)e; (void)t; diag_log("JNI_THROW"); return 0; }
static int ThrowNew(E e,void *c,const char *msg) { (void)e; diag_log("JNI_THROW_NEW %s %s",obj(c) ? obj(c)->cls : "?",msg ? msg : ""); return 0; }
static void *ExceptionOccurred(E e) { (void)e; return NULL; }
static void ExceptionDescribe(E e) { (void)e; }
static void ExceptionClear(E e) { (void)e; }
static void FatalError(E e,const char *msg) { (void)e; diag_log("JNI_FATAL %s",msg ? msg : ""); abort(); }
static int PushLocalFrame(E e,int n) { (void)e; (void)n; return 0; }
static void *PopLocalFrame(E e,void *r) { (void)e; return r; }
static void *NewGlobalRef(E e,void *r) { (void)e; JObj *o=obj(r); if (o) ++o->globals; return r; }
static void DeleteGlobalRef(E e,void *r) {
    (void)e; JObj *o=obj(r);
    if (!o || o->kind==K_CLASS) return;
    if (--o->globals<=0 && !o->local) destroy(o);
}
static void DeleteLocalRef(E e,void *r) {
    (void)e; JObj *o=obj(r);
    if (!o || o->kind==K_CLASS || o->dead) return;
    if (!o->local) { if (o->globals<=0) destroy(o); return; }
    o->dead=1;   /* freed with its frame unless a global keeps it */
}
static unsigned char IsSameObject(E e,void *a,void *b) { (void)e; return a==b; }
static void *NewLocalRef(E e,void *r) { (void)e; return r; }
static int EnsureLocalCapacity(E e,int n) { (void)e; (void)n; return 0; }
static void *AllocObject(E e,void *c) { (void)e; return obj(c) ? jni_object(obj(c)->cls) : NULL; }
static void *construct(void *c,void *method,JVal *args,int n) {
    JObj *k=obj(c);
    if (!k) return NULL;
    JObj *o=strcmp(k->cls,"java/lang/String") ? jni_object(k->cls) : jni_string("");
    if (o) java_new(method,o,args,n);
    return o;
}
static void *NewObjectV(E e,void *c,void *m,va_list ap) {
    (void)e; JMember *mm=m; JVal a[MAX_ARGS]={0};
    int n=mm ? decode_v(mm->sig,ap,a,MAX_ARGS) : 0;
    return construct(c,m,a,n);
}
static void *NewObject(E e,void *c,void *m,...) { va_list ap; va_start(ap,m); void *r=NewObjectV(e,c,m,ap); va_end(ap); return r; }
static void *NewObjectA(E e,void *c,void *m,const JVal *in) {
    (void)e; JMember *mm=m; JVal a[MAX_ARGS]={0};
    int n=mm ? count_args(mm->sig) : 0; if (n>MAX_ARGS) n=MAX_ARGS;
    if (in) memcpy(a,in,(size_t)n*sizeof *a);
    return construct(c,m,a,n);
}
static void *GetObjectClass(E e,void *o) { (void)e; return obj(o) ? jni_class(obj(o)->cls) : NULL; }
static unsigned char IsInstanceOf(E e,void *o,void *c) {
    (void)e;
    if (!o) return 1;
    JObj *a=obj(o), *k=obj(c);
    if (!a || !k) return 0;
    return !strcmp(k->cls,"java/lang/Object") || !strcmp(a->cls,k->cls);
}
static void *method_id(void *c,const char *n,const char *s,int is_static) {
    JObj *k=obj(c);
    if (!k) { diag_log("JNI_METHOD_NO_CLASS %s%s",n ? n : "?",s ? s : ""); return NULL; }
    return member(k->cls,n,s,is_static,0);
}
static void *GetMethodID(E e,void *c,const char *n,const char *s) { (void)e; return method_id(c,n,s,0); }
static void *GetStaticMethodID(E e,void *c,const char *n,const char *s) { (void)e; return method_id(c,n,s,1); }
static void *GetFieldID(E e,void *c,const char *n,const char *s) { (void)e; JObj *k=obj(c); return k ? member(k->cls,n,s,0,1) : NULL; }
static void *GetStaticFieldID(E e,void *c,const char *n,const char *s) { (void)e; JObj *k=obj(c); return k ? member(k->cls,n,s,1,1) : NULL; }

/* Call<Type>Method, CallNonvirtual<Type>Method and CallStatic<Type>Method. */
#define CALLS(Name,T,field) \
static T Call##Name##MethodV(E e,void *o,void *m,va_list ap) { (void)e; return (T)invoke_v(m,o,ap).field; } \
static T Call##Name##Method(E e,void *o,void *m,...) { va_list ap; va_start(ap,m); T r=Call##Name##MethodV(e,o,m,ap); va_end(ap); return r; } \
static T Call##Name##MethodA(E e,void *o,void *m,const JVal *a) { (void)e; return (T)invoke_a(m,o,a).field; } \
static T CallNonvirtual##Name##MethodV(E e,void *o,void *c,void *m,va_list ap) { (void)c; return Call##Name##MethodV(e,o,m,ap); } \
static T CallNonvirtual##Name##Method(E e,void *o,void *c,void *m,...) { (void)c; va_list ap; va_start(ap,m); T r=Call##Name##MethodV(e,o,m,ap); va_end(ap); return r; } \
static T CallNonvirtual##Name##MethodA(E e,void *o,void *c,void *m,const JVal *a) { (void)c; return Call##Name##MethodA(e,o,m,a); } \
static T CallStatic##Name##MethodV(E e,void *c,void *m,va_list ap) { (void)e; (void)c; return (T)invoke_v(m,NULL,ap).field; } \
static T CallStatic##Name##Method(E e,void *c,void *m,...) { va_list ap; va_start(ap,m); T r=CallStatic##Name##MethodV(e,c,m,ap); va_end(ap); return r; } \
static T CallStatic##Name##MethodA(E e,void *c,void *m,const JVal *a) { (void)e; (void)c; return (T)invoke_a(m,NULL,a).field; }
CALLS(Object,void *,l)
CALLS(Boolean,unsigned char,z)
CALLS(Byte,signed char,b)
CALLS(Char,uint16_t,c)
CALLS(Short,int16_t,s)
CALLS(Int,int32_t,i)
CALLS(Long,int64_t,j)
CALLS(Float,float,f)
CALLS(Double,double,d)
static void CallVoidMethodV(E e,void *o,void *m,va_list ap) { (void)e; invoke_v(m,o,ap); }
static void CallVoidMethod(E e,void *o,void *m,...) { va_list ap; va_start(ap,m); CallVoidMethodV(e,o,m,ap); va_end(ap); }
static void CallVoidMethodA(E e,void *o,void *m,const JVal *a) { (void)e; invoke_a(m,o,a); }
static void CallNonvirtualVoidMethodV(E e,void *o,void *c,void *m,va_list ap) { (void)c; CallVoidMethodV(e,o,m,ap); }
static void CallNonvirtualVoidMethod(E e,void *o,void *c,void *m,...) { (void)c; va_list ap; va_start(ap,m); CallVoidMethodV(e,o,m,ap); va_end(ap); }
static void CallNonvirtualVoidMethodA(E e,void *o,void *c,void *m,const JVal *a) { (void)c; CallVoidMethodA(e,o,m,a); }
static void CallStaticVoidMethodV(E e,void *c,void *m,va_list ap) { (void)e; (void)c; invoke_v(m,NULL,ap); }
static void CallStaticVoidMethod(E e,void *c,void *m,...) { va_list ap; va_start(ap,m); CallStaticVoidMethodV(e,c,m,ap); va_end(ap); }
static void CallStaticVoidMethodA(E e,void *c,void *m,const JVal *a) { (void)e; (void)c; invoke_a(m,NULL,a); }

/* Fields keep their value in the member (one value per field: the runner
 * only uses static fields and single objects). */
#define FIELDS(Name,T,field) \
static T Get##Name##Field(E e,void *o,void *f) { (void)e; (void)o; JMember *m=f; return m ? (T)m->value.field : (T)0; } \
static void Set##Name##Field(E e,void *o,void *f,T v) { (void)e; (void)o; JMember *m=f; if (m) m->value.field=v; } \
static T GetStatic##Name##Field(E e,void *c,void *f) { (void)e; (void)c; JMember *m=f; return m ? (T)m->value.field : (T)0; } \
static void SetStatic##Name##Field(E e,void *c,void *f,T v) { (void)e; (void)c; JMember *m=f; if (m) m->value.field=v; }
FIELDS(Object,void *,l)
FIELDS(Boolean,unsigned char,z)
FIELDS(Byte,signed char,b)
FIELDS(Char,uint16_t,c)
FIELDS(Short,int16_t,s)
FIELDS(Int,int32_t,i)
FIELDS(Long,int64_t,j)
FIELDS(Float,float,f)
FIELDS(Double,double,d)

static void *NewString(E e,const uint16_t *w,int32_t n) {
    (void)e;
    char *s=from_utf16(w,n<0 ? 0 : n);
    JObj *o=jni_string(s ? s : "");
    free(s);
    return o;
}
static int32_t GetStringLength(E e,void *s) { (void)e; JObj *o=obj(s); return o && o->kind==K_STRING ? o->len : 0; }
static const uint16_t *GetStringChars(E e,void *s,unsigned char *copy) {
    (void)e; JObj *o=obj(s);
    if (copy) *copy=0;
    if (!o || o->kind!=K_STRING) return NULL;
    if (!o->wide) o->wide=to_utf16(o->text,o->len);
    return o->wide;
}
static void ReleaseStringChars(E e,void *s,const uint16_t *c) { (void)e; (void)s; (void)c; }
static void *NewStringUTF(E e,const char *s) { (void)e; return s ? jni_string(s) : NULL; }
static int32_t GetStringUTFLength(E e,void *s) { (void)e; const char *t=jni_text(s); return t ? (int32_t)strlen(t) : 0; }
static const char *GetStringUTFChars(E e,void *s,unsigned char *copy) { (void)e; if (copy) *copy=0; return jni_text(s); }
static void ReleaseStringUTFChars(E e,void *s,const char *c) { (void)e; (void)s; (void)c; }
static int32_t GetArrayLength(E e,void *a) { (void)e; JObj *o=obj(a); return o && o->kind==K_ARRAY ? o->len : 0; }
static void *NewObjectArray(E e,int32_t n,void *c,void *init) {
    (void)e; (void)c;
    JObj *a=jni_array('L',n);
    if (a) for (int32_t i=0;i<n;++i) ((void **)a->data)[i]=init;
    return a;
}
static void *GetObjectArrayElement(E e,void *a,int32_t i) {
    (void)e; JObj *o=obj(a);
    return o && o->kind==K_ARRAY && o->elem=='L' && i>=0 && i<o->len ? ((void **)o->data)[i] : NULL;
}
static void SetObjectArrayElement(E e,void *a,int32_t i,void *v) {
    (void)e; JObj *o=obj(a);
    if (o && o->kind==K_ARRAY && o->elem=='L' && i>=0 && i<o->len) ((void **)o->data)[i]=v;
}
#define ARRAYS(Name,T,code) \
static void *New##Name##Array(E e,int32_t n) { (void)e; return jni_array(code,n); } \
static T *Get##Name##ArrayElements(E e,void *a,unsigned char *copy) { (void)e; if (copy) *copy=0; JObj *o=obj(a); return o && o->kind==K_ARRAY ? (T *)o->data : NULL; } \
static void Release##Name##ArrayElements(E e,void *a,T *p,int mode) { (void)e; (void)a; (void)p; (void)mode; } \
static void Get##Name##ArrayRegion(E e,void *a,int32_t s,int32_t n,T *buf) { \
    (void)e; JObj *o=obj(a); \
    if (o && o->kind==K_ARRAY && s>=0 && n>=0 && s<=o->len-n) memcpy(buf,(T *)o->data+s,(size_t)n*sizeof(T)); } \
static void Set##Name##ArrayRegion(E e,void *a,int32_t s,int32_t n,const T *buf) { \
    (void)e; JObj *o=obj(a); \
    if (o && o->kind==K_ARRAY && s>=0 && n>=0 && s<=o->len-n) memcpy((T *)o->data+s,buf,(size_t)n*sizeof(T)); }
ARRAYS(Boolean,uint8_t,'Z')
ARRAYS(Byte,int8_t,'B')
ARRAYS(Char,uint16_t,'C')
ARRAYS(Short,int16_t,'S')
ARRAYS(Int,int32_t,'I')
ARRAYS(Long,int64_t,'J')
ARRAYS(Float,float,'F')
ARRAYS(Double,double,'D')
typedef struct { const char *name, *sig; void *fn; } NativeMethod;
static int RegisterNatives(E e,void *c,const NativeMethod *m,int n) {
    (void)e;
    for (int i=0;i<n && i<4;++i) diag_log("JNI_REGISTER_NATIVES %s.%s%s",obj(c) ? obj(c)->cls : "?",m[i].name,m[i].sig);
    return 0;
}
static int UnregisterNatives(E e,void *c) { (void)e; (void)c; return 0; }
static int MonitorEnter(E e,void *o) { (void)e; (void)o; return 0; }
static int MonitorExit(E e,void *o) { (void)e; (void)o; return 0; }
static int GetJavaVM(E e,void **vm) { (void)e; *vm=jni_java_vm(); return 0; }
static void GetStringRegion(E e,void *s,int32_t start,int32_t n,uint16_t *buf) {
    const uint16_t *w=GetStringChars(e,s,NULL);
    JObj *o=obj(s);
    if (w && start>=0 && n>=0 && start<=o->len-n) memcpy(buf,w+start,(size_t)n*2);
}
static void GetStringUTFRegion(E e,void *s,int32_t start,int32_t n,char *buf) {
    const uint16_t *w=GetStringChars(e,s,NULL);
    JObj *o=obj(s);
    if (!w || start<0 || n<0 || start>o->len-n) { if (buf) *buf=0; return; }
    char *t=from_utf16(w+start,n);
    if (t) { strcpy(buf,t); free(t); }
}
static void *GetPrimitiveArrayCritical(E e,void *a,unsigned char *copy) { (void)e; if (copy) *copy=0; JObj *o=obj(a); return o && o->kind==K_ARRAY ? o->data : NULL; }
static void ReleasePrimitiveArrayCritical(E e,void *a,void *p,int mode) { (void)e; (void)a; (void)p; (void)mode; }
static const uint16_t *GetStringCritical(E e,void *s,unsigned char *copy) { return GetStringChars(e,s,copy); }
static void ReleaseStringCritical(E e,void *s,const uint16_t *c) { (void)e; (void)s; (void)c; }
static unsigned char ExceptionCheck(E e) { (void)e; return 0; }
static void *NewDirectByteBuffer(E e,void *address,int64_t cap) {
    (void)e; JObj *o=make(K_BUFFER,"java/nio/ByteBuffer");
    if (o) { o->data=address; o->capacity=cap; }
    return o;
}
static void *GetDirectBufferAddress(E e,void *b) { (void)e; JObj *o=obj(b); return o && o->kind==K_BUFFER ? o->data : NULL; }
static int64_t GetDirectBufferCapacity(E e,void *b) { (void)e; JObj *o=obj(b); return o && o->kind==K_BUFFER ? o->capacity : -1; }
static int GetObjectRefType(E e,void *o) { (void)e; return obj(o) ? (obj(o)->globals>0 ? 2 : 1) : 0; }
static void *GetModule(E e,void *c) { (void)e; (void)c; return NULL; }

#define S(i,f) [i]=(const void *)f
#define ARR(base,Name) S(base,Get##Name##ArrayElements), S(base+8,Release##Name##ArrayElements), S(base+16,Get##Name##ArrayRegion), S(base+24,Set##Name##ArrayRegion)
#define CALL3(i,Name) S(i,Call##Name##Method), S(i+1,Call##Name##MethodV), S(i+2,Call##Name##MethodA)
#define NV3(i,Name) S(i,CallNonvirtual##Name##Method), S(i+1,CallNonvirtual##Name##MethodV), S(i+2,CallNonvirtual##Name##MethodA)
#define ST3(i,Name) S(i,CallStatic##Name##Method), S(i+1,CallStatic##Name##MethodV), S(i+2,CallStatic##Name##MethodA)
static const void *const table[234]={
    S(4,GetVersion), S(5,DefineClass), S(6,FindClass), S(7,FromReflected), S(8,FromReflected),
    S(9,ToReflected), S(10,GetSuperclass), S(11,IsAssignableFrom), S(12,ToReflected),
    S(13,Throw), S(14,ThrowNew), S(15,ExceptionOccurred), S(16,ExceptionDescribe), S(17,ExceptionClear),
    S(18,FatalError), S(19,PushLocalFrame), S(20,PopLocalFrame), S(21,NewGlobalRef), S(22,DeleteGlobalRef),
    S(23,DeleteLocalRef), S(24,IsSameObject), S(25,NewLocalRef), S(26,EnsureLocalCapacity),
    S(27,AllocObject), S(28,NewObject), S(29,NewObjectV), S(30,NewObjectA), S(31,GetObjectClass),
    S(32,IsInstanceOf), S(33,GetMethodID),
    CALL3(34,Object), CALL3(37,Boolean), CALL3(40,Byte), CALL3(43,Char), CALL3(46,Short),
    CALL3(49,Int), CALL3(52,Long), CALL3(55,Float), CALL3(58,Double), CALL3(61,Void),
    NV3(64,Object), NV3(67,Boolean), NV3(70,Byte), NV3(73,Char), NV3(76,Short),
    NV3(79,Int), NV3(82,Long), NV3(85,Float), NV3(88,Double), NV3(91,Void),
    S(94,GetFieldID), S(95,GetObjectField), S(96,GetBooleanField), S(97,GetByteField), S(98,GetCharField),
    S(99,GetShortField), S(100,GetIntField), S(101,GetLongField), S(102,GetFloatField), S(103,GetDoubleField),
    S(104,SetObjectField), S(105,SetBooleanField), S(106,SetByteField), S(107,SetCharField), S(108,SetShortField),
    S(109,SetIntField), S(110,SetLongField), S(111,SetFloatField), S(112,SetDoubleField),
    S(113,GetStaticMethodID),
    ST3(114,Object), ST3(117,Boolean), ST3(120,Byte), ST3(123,Char), ST3(126,Short),
    ST3(129,Int), ST3(132,Long), ST3(135,Float), ST3(138,Double), ST3(141,Void),
    S(144,GetStaticFieldID), S(145,GetStaticObjectField), S(146,GetStaticBooleanField), S(147,GetStaticByteField),
    S(148,GetStaticCharField), S(149,GetStaticShortField), S(150,GetStaticIntField), S(151,GetStaticLongField),
    S(152,GetStaticFloatField), S(153,GetStaticDoubleField),
    S(154,SetStaticObjectField), S(155,SetStaticBooleanField), S(156,SetStaticByteField), S(157,SetStaticCharField),
    S(158,SetStaticShortField), S(159,SetStaticIntField), S(160,SetStaticLongField), S(161,SetStaticFloatField),
    S(162,SetStaticDoubleField),
    S(163,NewString), S(164,GetStringLength), S(165,GetStringChars), S(166,ReleaseStringChars),
    S(167,NewStringUTF), S(168,GetStringUTFLength), S(169,GetStringUTFChars), S(170,ReleaseStringUTFChars),
    S(171,GetArrayLength), S(172,NewObjectArray), S(173,GetObjectArrayElement), S(174,SetObjectArrayElement),
    S(175,NewBooleanArray), S(176,NewByteArray), S(177,NewCharArray), S(178,NewShortArray),
    S(179,NewIntArray), S(180,NewLongArray), S(181,NewFloatArray), S(182,NewDoubleArray),
    ARR(183,Boolean), ARR(184,Byte), ARR(185,Char), ARR(186,Short), ARR(187,Int), ARR(188,Long), ARR(189,Float), ARR(190,Double),
    S(215,RegisterNatives), S(216,UnregisterNatives), S(217,MonitorEnter), S(218,MonitorExit), S(219,GetJavaVM),
    S(220,GetStringRegion), S(221,GetStringUTFRegion), S(222,GetPrimitiveArrayCritical),
    S(223,ReleasePrimitiveArrayCritical), S(224,GetStringCritical), S(225,ReleaseStringCritical),
    S(226,NewGlobalRef), S(227,DeleteGlobalRef), S(228,ExceptionCheck), S(229,NewDirectByteBuffer),
    S(230,GetDirectBufferAddress), S(231,GetDirectBufferCapacity), S(232,GetObjectRefType), S(233,GetModule),
};
/* The JNI layout above is checked against jni.h's indices at start-up
 * (gm_jni_check): every slot from 4 to 233 must be filled. */
static const void *const *const env_value=table;
static const void *const *const *const env_pointer=&env_value;
void *jni_env(void) { return (void *)env_pointer; }

static int DestroyJavaVM(void *vm) { (void)vm; return 0; }
static int AttachCurrentThread(void *vm,void **env,void *args) { (void)vm; (void)args; *env=jni_env(); return 0; }
static int DetachCurrentThread(void *vm) { (void)vm; return 0; }
static int GetEnv(void *vm,void **env,int version) { (void)vm; (void)version; *env=jni_env(); return 0; }
static const void *const vm_table[8]={NULL,NULL,NULL,(const void *)DestroyJavaVM,(const void *)AttachCurrentThread,
    (const void *)DetachCurrentThread,(const void *)GetEnv,(const void *)AttachCurrentThread};
static const void *const *const vm_value=vm_table;
void *jni_java_vm(void) { return (void *)&vm_value; }

int gm_jni_check(void) {
    unsigned missing=0;
    for (unsigned i=4;i<234;++i) if (!table[i]) { if (missing<8) diag_log("JNI_SLOT_EMPTY %u",i); ++missing; }
    diag_log("JNI_TABLE slots=234 missing=%u objects=%u",missing,atomic_load(&live_objects));
    return missing ? 1 : 0;
}
unsigned gm_jni_live_objects(void) { return atomic_load(&live_objects); }
