/* GL entry points the runner gets through dlsym(libGLESv2) or
 * eglGetProcAddress, with ASTC support added.
 *
 * The game's texture pages are ASTC 6x6. The Switch's Mesa (nouveau) does
 * not list GL_KHR_texture_compression_astc_ldr, so the runner refuses to
 * create them. glGetString(GL_EXTENSIONS) gains the extension; ASTC uploads
 * first go to the driver as they are (the Tegra X1 samples ASTC itself) and,
 * if the driver rejects the format, are decoded on the CPU in strips and
 * re-encoded as DXT5 (S3TC is listed), or sent as RGBA8 when it is not. */
#ifdef __SWITCH__
#include "gm_gl.h"
#include "astc.h"
#include "diag.h"
#include <EGL/egl.h>
#include <GLES2/gl2.h>
#include <GLES2/gl2ext.h>
#include <switch.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <zlib.h>
#include "apk_assets.h"
#include "yoyo_imports.h"

#ifndef GL_COMPRESSED_RGBA_S3TC_DXT5_EXT
#define GL_COMPRESSED_RGBA_S3TC_DXT5_EXT 0x83F3
#endif

typedef const GLubyte *(*GetStringFn)(GLenum);
typedef GLenum (*GetErrorFn)(void);
typedef void (*CompTexFn)(GLenum,GLint,GLenum,GLsizei,GLsizei,GLint,GLsizei,const void *);
typedef void (*CompSubFn)(GLenum,GLint,GLint,GLint,GLsizei,GLsizei,GLenum,GLsizei,const void *);
typedef void (*TexImageFn)(GLenum,GLint,GLint,GLsizei,GLsizei,GLint,GLenum,GLenum,const void *);
typedef void (*TexSubFn)(GLenum,GLint,GLint,GLint,GLsizei,GLsizei,GLenum,GLenum,const void *);

static GetStringFn real_get_string;
static GetErrorFn real_get_error;
static CompTexFn real_comp_tex;
static CompSubFn real_comp_sub;
static TexImageFn real_tex_image;
static TexSubFn real_tex_sub;

static void load(void) {
    if (real_get_string) return;
    real_get_error=(GetErrorFn)eglGetProcAddress("glGetError");
    real_comp_tex=(CompTexFn)eglGetProcAddress("glCompressedTexImage2D");
    real_comp_sub=(CompSubFn)eglGetProcAddress("glCompressedTexSubImage2D");
    real_tex_image=(TexImageFn)eglGetProcAddress("glTexImage2D");
    real_tex_sub=(TexSubFn)eglGetProcAddress("glTexSubImage2D");
    real_get_string=(GetStringFn)eglGetProcAddress("glGetString");
}

/* -1 not probed yet, 1 the driver takes ASTC, 0 it does not */
static int hw_astc=-1;
static int has_s3tc=-1;
static unsigned long long sw_pages, sw_bytes, sw_ns;

static const GLubyte *gl_get_string(GLenum name) {
    load();
    const GLubyte *s=real_get_string(name);
    if (name!=GL_EXTENSIONS || !s) return s;
    static char *ext;
    if (!ext) {
        const char *base=(const char *)s;
        has_s3tc=strstr(base,"GL_EXT_texture_compression_s3tc")!=NULL;
        if (strstr(base,"GL_KHR_texture_compression_astc_ldr")) return s;
        size_t n=strlen(base);
        ext=malloc(n+48);
        if (!ext) return s;
        memcpy(ext,base,n);
        strcpy(ext+n,n && base[n-1]!=' ' ? " GL_KHR_texture_compression_astc_ldr" : "GL_KHR_texture_compression_astc_ldr");
        diag_log("GL_ASTC_EXTENSION added s3tc=%d",has_s3tc);
    }
    return (const GLubyte *)ext;
}

static void clear_errors(void) { for (int i=0;i<8 && real_get_error()!=GL_NO_ERROR;++i) {} }

/* Hardware path; returns 1 when the driver accepted the ASTC data. */
static int try_hardware(int sub,GLenum target,GLint level,GLint x,GLint y,GLsizei w,GLsizei h,GLenum fmt,GLsizei size,const void *data) {
    if (!hw_astc) return 0;
    clear_errors();
    if (sub) real_comp_sub(target,level,x,y,w,h,fmt,size,data);
    else real_comp_tex(target,level,fmt,w,h,0,size,data);
    GLenum e=real_get_error();
    if (hw_astc<0) {
        hw_astc=e==GL_NO_ERROR;
        diag_log("GL_ASTC_PROBE format=0x%x %dx%d error=0x%x -> %s",fmt,w,h,e,
                 hw_astc ? "hardware" : (has_s3tc>0 ? "software+DXT5" : "software+RGBA"));
    }
    return e==GL_NO_ERROR;
}

/* Decodes in strips of lcm(bh,4) rows: a whole 4096x4096 RGBA page is
 * never held, only its DXT5 copy (16 MB) or one RGBA strip. */
static void software(int sub,GLenum target,GLint level,GLint x,GLint y,GLsizei w,GLsizei h,int bw,int bh,const void *data) {
    u64 t0=armGetSystemTick();
    int dxt=has_s3tc>0 && !(w&3) && !(h&3) && !(x&3) && !(y&3);
    if (!sub) {
        if (dxt) real_comp_tex(target,level,GL_COMPRESSED_RGBA_S3TC_DXT5_EXT,w,h,0,0,NULL);
        else real_tex_image(target,level,GL_RGBA,w,h,0,GL_RGBA,GL_UNSIGNED_BYTE,NULL);
        /* Mesa may refuse a NULL compressed image: allocate it filled then. */
        if (dxt && real_get_error()!=GL_NO_ERROR) {
            uint8_t *zero=calloc((size_t)w*h,1);
            if (!zero) { diag_log("GL_ASTC_OOM %dx%d",w,h); return; }
            real_comp_tex(target,level,GL_COMPRESSED_RGBA_S3TC_DXT5_EXT,w,h,0,w*h,zero);
            free(zero);
        }
    }
    if (!data) return;
    int strip=bh%4==0 ? bh : bh%2==0 ? bh*2 : bh*4;
    uint8_t *rgba=malloc((size_t)w*strip*4);
    uint8_t *bc=dxt ? malloc((size_t)w*strip) : NULL;
    if (!rgba || (dxt && !bc)) { free(rgba); free(bc); diag_log("GL_ASTC_OOM %dx%d",w,h); return; }
    for (int y0=0;y0<h;y0+=strip) {
        int rows=h-y0<strip ? h-y0 : strip;
        astc_decode_rows(data,w,h,bw,bh,y0/bh,(y0+rows+bh-1)/bh,rgba);
        if (dxt) {
            for (int r=0;r<rows;r+=4) bc3_encode_row(rgba+(size_t)r*w*4,w,bc+(size_t)(r/4)*(w/4)*16);
            real_comp_sub(target,level,x,y+y0,w,rows,GL_COMPRESSED_RGBA_S3TC_DXT5_EXT,w*rows,bc);
        } else {
            real_tex_sub(target,level,x,y+y0,w,rows,GL_RGBA,GL_UNSIGNED_BYTE,rgba);
        }
    }
    free(rgba); free(bc);
    GLenum e=real_get_error();
    u64 ns=armTicksToNs(armGetSystemTick()-t0);
    sw_pages++; sw_bytes+=(size_t)w*h*(dxt ? 1 : 4); sw_ns+=ns;
    diag_log("GL_ASTC_SOFT %dx%d level=%d %s %llums error=0x%x total_pages=%llu total_mb=%llu",
             w,h,level,dxt ? "dxt5" : "rgba",(unsigned long long)(ns/1000000),e,
             sw_pages,sw_bytes>>20);
}

/* ---- parallel ASTC decode (0.6.9) -----------------------------------------
 * The driver takes ASTC but decodes it itself, on the game thread, to RGBA
 * (Mesa's _mesa_unpack_astc_2d_ldr): a 4096x4096 page held the game for
 * ~760 ms the first time it was drawn (0.6.8 SLOW_FRAME log). The same
 * RGBA (same memory, same pixels) is now decoded on three cores: the game
 * thread and two helpers decode a strip each per round, then the game
 * thread uploads the strips (GL stays on the game thread). A file
 * switch/hmd/mesa-astc gives the driver the ASTC data again. */
#include <pthread.h>
#include <sys/stat.h>
#define HELPERS 2
typedef struct { const uint8_t *data; int w,h,bw,bh,by0,by1; uint8_t *out; } Strip;
static pthread_mutex_t pool_lock=PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t pool_go=PTHREAD_COND_INITIALIZER, pool_done=PTHREAD_COND_INITIALIZER;
static Strip pool_job[HELPERS];
static unsigned pool_round, pool_left;
static int pool_state;   /* 0 not started, 1 running, -1 unavailable */
static void decode_strip(const Strip *s) {
    if (s->by1>s->by0) astc_decode_rows(s->data,s->w,s->h,s->bw,s->bh,s->by0,s->by1,s->out);
}
static void *pool_main(void *arg) {
    int me=(int)(intptr_t)arg;
    unsigned seen=0;
    pthread_mutex_lock(&pool_lock);
    for (;;) {
        while (pool_round==seen) pthread_cond_wait(&pool_go,&pool_lock);
        seen=pool_round;
        Strip job=pool_job[me];
        pthread_mutex_unlock(&pool_lock);
        decode_strip(&job);
        pthread_mutex_lock(&pool_lock);
        if (!--pool_left) pthread_cond_signal(&pool_done);
    }
    return NULL;
}
static int pool_ready(void) {
    if (!pool_state) {
        struct stat st;
        if (!stat("sdmc:/switch/hmd/mesa-astc",&st)) { pool_state=-1; diag_log("ASTC_PARALLEL off (mesa-astc)"); return 0; }
        pool_state=1;
        for (int i=0;i<HELPERS;++i) {
            pthread_t t;
            if (pthread_create(&t,NULL,pool_main,(void *)(intptr_t)i)) { pool_state=-1; break; }
            pthread_detach(t);
        }
        diag_log("ASTC_PARALLEL %s",pool_state==1 ? "on (3 cores)" : "failed");
    }
    return pool_state==1;
}
/* Returns 0 when it could not run (no helpers, no memory): the caller
 * then gives the driver the ASTC data as before. */
static int parallel_decode(int sub,GLenum target,GLint level,GLint x,GLint y,GLsizei w,GLsizei h,int bw,int bh,const void *data) {
    if (!data || !pool_ready()) return 0;
    int rows_per=bh*(256/bh);                       /* strip height, whole blocks */
    size_t strip_bytes=(size_t)w*rows_per*4;
    uint8_t *buf=malloc(strip_bytes*(HELPERS+1));
    if (!buf) return 0;
    u64 t0=armGetSystemTick();
    if (!sub) real_tex_image(target,level,GL_RGBA,w,h,0,GL_RGBA,GL_UNSIGNED_BYTE,NULL);
    int blocks_y=(h+bh-1)/bh, per=rows_per/bh;
    for (int by=0;by<blocks_y;by+=per*(HELPERS+1)) {
        Strip mine;
        pthread_mutex_lock(&pool_lock);
        for (int i=0;i<=HELPERS;++i) {
            int a=by+i*per, b=a+per;
            if (a>blocks_y) a=blocks_y;
            if (b>blocks_y) b=blocks_y;
            Strip st={data,w,h,bw,bh,a,b,buf+strip_bytes*i};
            if (i<HELPERS) pool_job[i]=st; else mine=st;
        }
        pool_left=HELPERS; pool_round++;
        pthread_cond_broadcast(&pool_go);
        pthread_mutex_unlock(&pool_lock);
        decode_strip(&mine);
        pthread_mutex_lock(&pool_lock);
        while (pool_left) pthread_cond_wait(&pool_done,&pool_lock);
        pthread_mutex_unlock(&pool_lock);
        for (int i=0;i<=HELPERS;++i) {
            int a=by+i*per, b=a+per;
            if (a>=blocks_y) break;
            if (b>blocks_y) b=blocks_y;
            int py=a*bh, ph=b*bh>h ? h-py : (b-a)*bh;
            real_tex_sub(target,level,x,y+py,w,ph,GL_RGBA,GL_UNSIGNED_BYTE,buf+strip_bytes*i);
        }
    }
    free(buf);
    static unsigned logged;
    if (logged++<40) diag_log("ASTC_PARALLEL %dx%d level=%d %llums",w,h,level,(unsigned long long)(armTicksToNs(armGetSystemTick()-t0)/1000000));
    return 1;
}

/* Per-frame counts of uploads and shader builds (0.6.8): the main loop
 * logs them with each slow frame. Game thread only. */
static GmGlCounts counts;
void gm_gl_counts_take(GmGlCounts *out) { *out=counts; memset(&counts,0,sizeof counts); }
typedef void (*ShaderFn)(GLuint);
static ShaderFn real_compile, real_link;
static TexImageFn real_tex_image2;
static void gl_compile(GLuint s) {
    u64 t=armGetSystemTick(); real_compile(s);
    counts.compiles++; counts.shader_us+=armTicksToNs(armGetSystemTick()-t)/1000;
}
static void gl_link(GLuint p) {
    u64 t=armGetSystemTick(); real_link(p);
    counts.links++; counts.shader_us+=armTicksToNs(armGetSystemTick()-t)/1000;
}
static void gl_tex_image(GLenum target,GLint level,GLint ifmt,GLsizei w,GLsizei h,GLint border,GLenum fmt,GLenum type,const void *data) {
    u64 t=armGetSystemTick(); real_tex_image2(target,level,ifmt,w,h,border,fmt,type,data);
    counts.uploads++; counts.upload_kb+=(unsigned)((size_t)w*h*4/1024); counts.upload_us+=armTicksToNs(armGetSystemTick()-t)/1000;
}
static void gl_comp_tex_timed(GLenum target,GLint level,GLenum fmt,GLsizei w,GLsizei h,GLint border,GLsizei size,const void *data);
static void gl_comp_tex(GLenum target,GLint level,GLenum fmt,GLsizei w,GLsizei h,GLint border,GLsizei size,const void *data) {
    u64 t=armGetSystemTick();
    gl_comp_tex_timed(target,level,fmt,w,h,border,size,data);
    counts.uploads++; counts.upload_kb+=(unsigned)(size/1024); counts.upload_us+=armTicksToNs(armGetSystemTick()-t)/1000;
}
static void gl_comp_tex_timed(GLenum target,GLint level,GLenum fmt,GLsizei w,GLsizei h,GLint border,GLsizei size,const void *data) {
    load();
    int bw,bh;
    if (!astc_footprint(fmt,&bw,&bh)) { real_comp_tex(target,level,fmt,w,h,border,size,data); return; }
    if (hw_astc>0 && (size_t)size>=astc_size(w,h,bw,bh) && parallel_decode(0,target,level,0,0,w,h,bw,bh,data)) return;
    if (try_hardware(0,target,level,0,0,w,h,fmt,size,data)) return;
    if (data && (size_t)size<astc_size(w,h,bw,bh)) { diag_log("GL_ASTC_SHORT size=%d %dx%d",size,w,h); return; }
    software(0,target,level,0,0,w,h,bw,bh,data);
}
static void gl_comp_sub(GLenum target,GLint level,GLint x,GLint y,GLsizei w,GLsizei h,GLenum fmt,GLsizei size,const void *data) {
    load();
    int bw,bh;
    if (!astc_footprint(fmt,&bw,&bh)) { real_comp_sub(target,level,x,y,w,h,fmt,size,data); return; }
    if (try_hardware(1,target,level,x,y,w,h,fmt,size,data)) return;
    if (!data || (size_t)size<astc_size(w,h,bw,bh)) { diag_log("GL_ASTC_SHORT size=%d %dx%d",size,w,h); return; }
    software(1,target,level,x,y,w,h,bw,bh,data);
}

/* ---- loading screen ------------------------------------------------------
 * As on Android, where the activity shows assets/splash.png while Startup
 * reads the 181 MB game.droid (the game's own loading screen, with the logo,
 * comes after): the picture is read from the user's APK and drawn, scaled
 * to cover the screen, in every swap buffer. */
typedef void (*Fn)();
#define GLF(name) ((Fn)eglGetProcAddress(#name))
static uint32_t be32(const uint8_t *p) { return (uint32_t)p[0]<<24|(uint32_t)p[1]<<16|(uint32_t)p[2]<<8|p[3]; }
/* 8-bit RGBA or RGB, non-interlaced PNG -> RGBA8. */
uint8_t *gm_png_rgba(const uint8_t *png,size_t len,int *w,int *h) {
    if (len<33 || memcmp(png,"\x89PNG\r\n\x1a\n",8)) return NULL;
    int W=(int)be32(png+16), H=(int)be32(png+20), depth=png[24], type=png[25];
    if (depth!=8 || (type!=6 && type!=2) || png[28] || W<=0 || H<=0 || W>8192 || H>8192) return NULL;
    int ch=type==6 ? 4 : 3;
    size_t row=(size_t)W*ch, raw_len=(row+1)*H;
    uint8_t *raw=malloc(raw_len), *out=malloc((size_t)W*H*4);
    if (!raw || !out) { free(raw); free(out); return NULL; }
    z_stream z; memset(&z,0,sizeof z);
    inflateInit(&z);
    z.next_out=raw; z.avail_out=(uInt)raw_len;
    int zr=Z_OK;
    for (size_t p=8;p+12<=len && zr!=Z_STREAM_END;) {
        uint32_t n=be32(png+p);
        if (p+12+n>len) break;
        if (!memcmp(png+p+4,"IDAT",4)) {
            z.next_in=(Bytef *)png+p+8; z.avail_in=n;
            zr=inflate(&z,Z_NO_FLUSH);
            if (zr!=Z_OK && zr!=Z_STREAM_END) break;
        }
        p+=12+n;
    }
    inflateEnd(&z);
    if (zr!=Z_STREAM_END) { free(raw); free(out); return NULL; }
    uint8_t *prev=NULL;
    for (int y=0;y<H;++y) {
        uint8_t *line=raw+y*(row+1), f=line[0], *cur=line+1;
        for (size_t x=0;x<row;++x) {
            int a=x>=(size_t)ch ? cur[x-ch] : 0, b=prev ? prev[x] : 0, c=(prev && x>=(size_t)ch) ? prev[x-ch] : 0, v=cur[x];
            switch (f) {
            case 1: v+=a; break;
            case 2: v+=b; break;
            case 3: v+=(a+b)>>1; break;
            case 4: { int pp=a+b-c, pa=abs(pp-a), pb=abs(pp-b), pc=abs(pp-c);
                      v+=(pa<=pb && pa<=pc) ? a : pb<=pc ? b : c; break; }
            }
            cur[x]=(uint8_t)v;
        }
        for (int x=0;x<W;++x) {
            uint8_t *o=out+((size_t)y*W+x)*4, *i=cur+(size_t)x*ch;
            o[0]=i[0]; o[1]=i[1]; o[2]=i[2]; o[3]=ch==4 ? i[3] : 255;
        }
        prev=cur;
    }
    free(raw);
    *w=W; *h=H;
    return out;
}
static uint8_t *splash_rgba(int *W,int *H) {
    void *asset=yyAssetOpen(apk_asset_manager(),"splash.png",3);
    if (!asset) return NULL;
    size_t len=(size_t)yyAssetLength(asset);
    uint8_t *png=malloc(len);
    int got=png ? yyAssetRead(asset,png,len) : -1;
    yyAssetClose(asset);
    uint8_t *px=got==(int)len ? gm_png_rgba(png,len,W,H) : NULL;
    free(png);
    return px;
}
void gm_splash(EGLDisplay dpy,EGLSurface surf) {
    int W=0,H=0;
    uint8_t *px=splash_rgba(&W,&H);
    if (!px) { diag_log("SPLASH absent or unreadable"); return; }
    /* cover 1280x720, centred */
    float s=1280.0f/W>720.0f/H ? 1280.0f/W : 720.0f/H;
    float qx=W*s/1280.0f, qy=H*s/720.0f;
    GLuint tex=0, prog, vs, fs, buf=0;
    ((void (*)(GLsizei,GLuint *))GLF(glGenTextures))(1,&tex);
    ((void (*)(GLenum,GLuint))GLF(glBindTexture))(GL_TEXTURE_2D,tex);
    void (*param)(GLenum,GLenum,GLint)=(void (*)(GLenum,GLenum,GLint))GLF(glTexParameteri);
    param(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,GL_LINEAR); param(GL_TEXTURE_2D,GL_TEXTURE_MAG_FILTER,GL_LINEAR);
    param(GL_TEXTURE_2D,GL_TEXTURE_WRAP_S,GL_CLAMP_TO_EDGE); param(GL_TEXTURE_2D,GL_TEXTURE_WRAP_T,GL_CLAMP_TO_EDGE);
    load();
    real_tex_image(GL_TEXTURE_2D,0,GL_RGBA,W,H,0,GL_RGBA,GL_UNSIGNED_BYTE,px);
    free(px);
    static const char *vsrc="attribute vec2 p; varying vec2 t; void main(){ t=vec2(p.x*0.5+0.5,0.5-p.y*0.5); gl_Position=vec4(p,0.0,1.0); }";
    static const char *fsrc="precision mediump float; varying vec2 t; uniform sampler2D s; void main(){ gl_FragColor=texture2D(s,t); }";
    GLuint (*mk)(GLenum)=(GLuint (*)(GLenum))GLF(glCreateShader);
    void (*src)(GLuint,GLsizei,const char *const *,const GLint *)=(void (*)(GLuint,GLsizei,const char *const *,const GLint *))GLF(glShaderSource);
    void (*comp)(GLuint)=(void (*)(GLuint))GLF(glCompileShader);
    vs=mk(GL_VERTEX_SHADER); src(vs,1,&vsrc,NULL); comp(vs);
    fs=mk(GL_FRAGMENT_SHADER); src(fs,1,&fsrc,NULL); comp(fs);
    prog=((GLuint (*)(void))GLF(glCreateProgram))();
    void (*attach)(GLuint,GLuint)=(void (*)(GLuint,GLuint))GLF(glAttachShader);
    attach(prog,vs); attach(prog,fs);
    ((void (*)(GLuint,GLuint,const char *))GLF(glBindAttribLocation))(prog,0,"p");
    ((void (*)(GLuint))GLF(glLinkProgram))(prog);
    ((void (*)(GLuint))GLF(glUseProgram))(prog);
    const float quad[8]={-qx,-qy, qx,-qy, -qx,qy, qx,qy};
    ((void (*)(GLsizei,GLuint *))GLF(glGenBuffers))(1,&buf);
    ((void (*)(GLenum,GLuint))GLF(glBindBuffer))(GL_ARRAY_BUFFER,buf);
    ((void (*)(GLenum,GLsizeiptr,const void *,GLenum))GLF(glBufferData))(GL_ARRAY_BUFFER,sizeof quad,quad,GL_STATIC_DRAW);
    ((void (*)(GLuint,GLint,GLenum,GLboolean,GLsizei,const void *))GLF(glVertexAttribPointer))(0,2,GL_FLOAT,GL_FALSE,0,NULL);
    ((void (*)(GLuint))GLF(glEnableVertexAttribArray))(0);
    ((void (*)(GLint,GLint,GLsizei,GLsizei))GLF(glViewport))(0,0,1280,720);
    ((void (*)(GLfloat,GLfloat,GLfloat,GLfloat))GLF(glClearColor))(0,0,0,1);
    void (*draw)(GLenum,GLint,GLsizei)=(void (*)(GLenum,GLint,GLsizei))GLF(glDrawArrays);
    for (int i=0;i<3;++i) { ((void (*)(GLbitfield))GLF(glClear))(GL_COLOR_BUFFER_BIT); draw(GL_TRIANGLE_STRIP,0,4); eglSwapBuffers(dpy,surf); }
    /* Leave GL as the runner expects to find it. */
    ((void (*)(GLuint))GLF(glDisableVertexAttribArray))(0);
    ((void (*)(GLenum,GLuint))GLF(glBindBuffer))(GL_ARRAY_BUFFER,0);
    ((void (*)(GLsizei,const GLuint *))GLF(glDeleteBuffers))(1,&buf);
    ((void (*)(GLuint))GLF(glUseProgram))(0);
    ((void (*)(GLuint))GLF(glDeleteProgram))(prog);
    void (*delsh)(GLuint)=(void (*)(GLuint))GLF(glDeleteShader);
    delsh(vs); delsh(fs);
    ((void (*)(GLenum,GLuint))GLF(glBindTexture))(GL_TEXTURE_2D,0);
    ((void (*)(GLsizei,const GLuint *))GLF(glDeleteTextures))(1,&tex);
    diag_log("SPLASH shown %dx%d error=0x%x",W,H,real_get_error());
}

/* ---- controller pointer --------------------------------------------------
 * A round pointer drawn over the game's frame just before the swap, while
 * the Joy-Con drive it (gm_host.c). Every GL state it touches is read back
 * and restored, so the runner finds GL as it left it. */
typedef struct {
    void (*GetIntegerv)(GLenum,GLint *);
    GLboolean (*IsEnabled)(GLenum);
    void (*Enable)(GLenum), (*Disable)(GLenum);
    void (*UseProgram)(GLuint);
    void (*BindBuffer)(GLenum,GLuint);
    void (*BindFramebuffer)(GLenum,GLuint);
    void (*Viewport)(GLint,GLint,GLsizei,GLsizei);
    void (*BlendFuncSeparate)(GLenum,GLenum,GLenum,GLenum);
    void (*BlendEquationSeparate)(GLenum,GLenum);
    void (*ColorMask)(GLboolean,GLboolean,GLboolean,GLboolean);
    void (*GetBooleanv)(GLenum,GLboolean *);
    void (*GetVertexAttribiv)(GLuint,GLenum,GLint *);
    void (*GetVertexAttribPointerv)(GLuint,GLenum,void **);
    void (*VertexAttribPointer)(GLuint,GLint,GLenum,GLboolean,GLsizei,const void *);
    void (*EnableVertexAttribArray)(GLuint), (*DisableVertexAttribArray)(GLuint);
    void (*Uniform3f)(GLint,GLfloat,GLfloat,GLfloat);
    void (*DrawArrays)(GLenum,GLint,GLsizei);
} CursorGL;
static CursorGL cg;
static GLuint cursor_prog;
static GLint cursor_u;
static int cursor_ready;
static int cursor_setup(void) {
    if (cursor_ready) return cursor_ready>0;
    cursor_ready=-1;
#define CG(f) if (!(*(void **)&cg.f=(void *)eglGetProcAddress("gl" #f))) return 0
    CG(GetIntegerv); CG(IsEnabled); CG(Enable); CG(Disable); CG(UseProgram); CG(BindBuffer); CG(BindFramebuffer);
    CG(Viewport); CG(BlendFuncSeparate); CG(BlendEquationSeparate); CG(ColorMask); CG(GetBooleanv);
    CG(GetVertexAttribiv); CG(GetVertexAttribPointerv); CG(VertexAttribPointer); CG(EnableVertexAttribArray);
    CG(DisableVertexAttribArray); CG(Uniform3f); CG(DrawArrays);
#undef CG
    static const char *vsrc="attribute vec2 p; void main(){ gl_Position=vec4(p,0.0,1.0); }";
    /* c = centre (window pixels, origin bottom-left), z = radius: white
     * disc, dark ring, soft edge. */
    static const char *fsrc="precision mediump float; uniform vec3 c; void main(){"
        " float d=distance(gl_FragCoord.xy,c.xy)/c.z;"
        " if (d>1.0) discard;"
        " vec3 col=d<0.62 ? vec3(1.0) : vec3(0.1,0.1,0.12);"
        " float a=d<0.62 ? 0.95 : 0.85*clamp((1.0-d)*6.0,0.0,1.0)+0.1;"
        " gl_FragColor=vec4(col,a); }";
    GLuint (*mk)(GLenum)=(GLuint (*)(GLenum))GLF(glCreateShader);
    void (*src)(GLuint,GLsizei,const char *const *,const GLint *)=(void (*)(GLuint,GLsizei,const char *const *,const GLint *))GLF(glShaderSource);
    void (*comp)(GLuint)=(void (*)(GLuint))GLF(glCompileShader);
    GLuint vs=mk(GL_VERTEX_SHADER); src(vs,1,&vsrc,NULL); comp(vs);
    GLuint fs=mk(GL_FRAGMENT_SHADER); src(fs,1,&fsrc,NULL); comp(fs);
    cursor_prog=((GLuint (*)(void))GLF(glCreateProgram))();
    void (*attach)(GLuint,GLuint)=(void (*)(GLuint,GLuint))GLF(glAttachShader);
    attach(cursor_prog,vs); attach(cursor_prog,fs);
    ((void (*)(GLuint,GLuint,const char *))GLF(glBindAttribLocation))(cursor_prog,0,"p");
    ((void (*)(GLuint))GLF(glLinkProgram))(cursor_prog);
    GLint linked=0;
    ((void (*)(GLuint,GLenum,GLint *))GLF(glGetProgramiv))(cursor_prog,GL_LINK_STATUS,&linked);
    cursor_u=((GLint (*)(GLuint,const char *))GLF(glGetUniformLocation))(cursor_prog,"c");
    diag_log("CURSOR_GL program=%u linked=%d",cursor_prog,linked);
    if (!linked) return 0;
    cursor_ready=1;
    return 1;
}
void gm_cursor_draw(float x,float y,int width,int height) {
    if (!cursor_setup()) return;
    const float r=13.0f;
    /* save */
    GLint prog=0, abuf=0, fbo=0, vp[4], bsrc_rgb, bdst_rgb, bsrc_a, bdst_a, beq_rgb, beq_a;
    GLboolean mask[4];
    cg.GetIntegerv(GL_CURRENT_PROGRAM,&prog); cg.GetIntegerv(GL_ARRAY_BUFFER_BINDING,&abuf);
    cg.GetIntegerv(GL_FRAMEBUFFER_BINDING,&fbo); cg.GetIntegerv(GL_VIEWPORT,vp);
    cg.GetIntegerv(GL_BLEND_SRC_RGB,&bsrc_rgb); cg.GetIntegerv(GL_BLEND_DST_RGB,&bdst_rgb);
    cg.GetIntegerv(GL_BLEND_SRC_ALPHA,&bsrc_a); cg.GetIntegerv(GL_BLEND_DST_ALPHA,&bdst_a);
    cg.GetIntegerv(GL_BLEND_EQUATION_RGB,&beq_rgb); cg.GetIntegerv(GL_BLEND_EQUATION_ALPHA,&beq_a);
    cg.GetBooleanv(GL_COLOR_WRITEMASK,mask);
    static const GLenum caps[]={GL_BLEND,GL_SCISSOR_TEST,GL_DEPTH_TEST,GL_STENCIL_TEST,GL_CULL_FACE};
    GLboolean on[5];
    for (int i=0;i<5;++i) on[i]=cg.IsEnabled(caps[i]);
    GLint a_on=0, a_size=4, a_type=GL_FLOAT, a_norm=0, a_stride=0, a_buf=0; void *a_ptr=NULL;
    cg.GetVertexAttribiv(0,GL_VERTEX_ATTRIB_ARRAY_ENABLED,&a_on); cg.GetVertexAttribiv(0,GL_VERTEX_ATTRIB_ARRAY_SIZE,&a_size);
    cg.GetVertexAttribiv(0,GL_VERTEX_ATTRIB_ARRAY_TYPE,&a_type); cg.GetVertexAttribiv(0,GL_VERTEX_ATTRIB_ARRAY_NORMALIZED,&a_norm);
    cg.GetVertexAttribiv(0,GL_VERTEX_ATTRIB_ARRAY_STRIDE,&a_stride); cg.GetVertexAttribiv(0,GL_VERTEX_ATTRIB_ARRAY_BUFFER_BINDING,&a_buf);
    cg.GetVertexAttribPointerv(0,GL_VERTEX_ATTRIB_ARRAY_POINTER,&a_ptr);
    /* draw */
    float sx=(float)width/1280.0f, sy=(float)height/720.0f;
    float cx=x*sx, cy=(float)height-y*sy, rr=r*sx;
    float x0=(cx-rr)/width*2-1, x1=(cx+rr)/width*2-1, y0=(cy-rr)/height*2-1, y1=(cy+rr)/height*2-1;
    const float quad[8]={x0,y0, x1,y0, x0,y1, x1,y1};
    cg.BindFramebuffer(GL_FRAMEBUFFER,0);
    cg.Viewport(0,0,width,height);
    for (int i=1;i<5;++i) cg.Disable(caps[i]);
    cg.Enable(GL_BLEND);
    cg.BlendEquationSeparate(GL_FUNC_ADD,GL_FUNC_ADD);
    cg.BlendFuncSeparate(GL_SRC_ALPHA,GL_ONE_MINUS_SRC_ALPHA,GL_ONE,GL_ONE_MINUS_SRC_ALPHA);
    cg.ColorMask(1,1,1,1);
    cg.UseProgram(cursor_prog);
    cg.Uniform3f(cursor_u,cx,cy,rr);
    cg.BindBuffer(GL_ARRAY_BUFFER,0);
    cg.VertexAttribPointer(0,2,GL_FLOAT,GL_FALSE,0,quad);
    cg.EnableVertexAttribArray(0);
    cg.DrawArrays(GL_TRIANGLE_STRIP,0,4);
    /* restore */
    cg.BindBuffer(GL_ARRAY_BUFFER,(GLuint)a_buf);
    cg.VertexAttribPointer(0,a_size,(GLenum)a_type,(GLboolean)a_norm,a_stride,a_ptr);
    if (a_on) cg.EnableVertexAttribArray(0); else cg.DisableVertexAttribArray(0);
    cg.BindBuffer(GL_ARRAY_BUFFER,(GLuint)abuf);
    cg.UseProgram((GLuint)prog);
    cg.ColorMask(mask[0],mask[1],mask[2],mask[3]);
    cg.BlendEquationSeparate((GLenum)beq_rgb,(GLenum)beq_a);
    cg.BlendFuncSeparate((GLenum)bsrc_rgb,(GLenum)bdst_rgb,(GLenum)bsrc_a,(GLenum)bdst_a);
    for (int i=0;i<5;++i) { if (on[i]) cg.Enable(caps[i]); else cg.Disable(caps[i]); }
    cg.Viewport(vp[0],vp[1],vp[2],vp[3]);
    cg.BindFramebuffer(GL_FRAMEBUFFER,(GLuint)fbo);
}

/* Loading screen (0.7.1): the splash image behind the bar. The image is
 * a texture attached to a framebuffer of ours and copied to the screen
 * with glBlitFramebuffer (no program, buffer or vertex state touched);
 * the bar is scissored clears. Everything changed is restored. */
#ifndef GL_READ_FRAMEBUFFER
#define GL_READ_FRAMEBUFFER 0x8CA8
#define GL_DRAW_FRAMEBUFFER 0x8CA9
#define GL_READ_FRAMEBUFFER_BINDING 0x8CAA
#define GL_DRAW_FRAMEBUFFER_BINDING 0x8CA6
#endif
static GLuint bg_tex, bg_fbo;
static int bg_w, bg_h;
void gm_progress_begin(void) {
    if (bg_fbo || !cursor_setup()) return;
    int W=0,H=0;
    uint8_t *px=splash_rgba(&W,&H);
    if (!px) { diag_log("LOADING_BG none"); return; }
    load();
    GLint tex_was=0, fbo_was=0;
    cg.GetIntegerv(GL_TEXTURE_BINDING_2D,&tex_was); cg.GetIntegerv(GL_FRAMEBUFFER_BINDING,&fbo_was);
    ((void (*)(GLsizei,GLuint *))GLF(glGenTextures))(1,&bg_tex);
    ((void (*)(GLenum,GLuint))GLF(glBindTexture))(GL_TEXTURE_2D,bg_tex);
    void (*param)(GLenum,GLenum,GLint)=(void (*)(GLenum,GLenum,GLint))GLF(glTexParameteri);
    param(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,GL_LINEAR); param(GL_TEXTURE_2D,GL_TEXTURE_MAG_FILTER,GL_LINEAR);
    real_tex_image(GL_TEXTURE_2D,0,GL_RGBA,W,H,0,GL_RGBA,GL_UNSIGNED_BYTE,px);
    free(px);
    ((void (*)(GLsizei,GLuint *))GLF(glGenFramebuffers))(1,&bg_fbo);
    cg.BindFramebuffer(GL_FRAMEBUFFER,bg_fbo);
    ((void (*)(GLenum,GLenum,GLenum,GLuint,GLint))GLF(glFramebufferTexture2D))(GL_FRAMEBUFFER,GL_COLOR_ATTACHMENT0,GL_TEXTURE_2D,bg_tex,0);
    GLenum st=((GLenum (*)(GLenum))GLF(glCheckFramebufferStatus))(GL_FRAMEBUFFER);
    cg.BindFramebuffer(GL_FRAMEBUFFER,(GLuint)fbo_was);
    ((void (*)(GLenum,GLuint))GLF(glBindTexture))(GL_TEXTURE_2D,(GLuint)tex_was);
    bg_w=W; bg_h=H;
    diag_log("LOADING_BG %dx%d fbo_status=0x%x",W,H,st);
    if (st!=GL_FRAMEBUFFER_COMPLETE) gm_progress_end();
}
void gm_progress_end(void) {
    if (bg_fbo) ((void (*)(GLsizei,const GLuint *))GLF(glDeleteFramebuffers))(1,&bg_fbo);
    if (bg_tex) ((void (*)(GLsizei,const GLuint *))GLF(glDeleteTextures))(1,&bg_tex);
    bg_fbo=bg_tex=0;
}
void gm_progress_draw(int done,int total,int width,int height) {
    if (!cursor_setup() || total<=0) return;
    void (*scissor)(GLint,GLint,GLsizei,GLsizei)=(void (*)(GLint,GLint,GLsizei,GLsizei))GLF(glScissor);
    void (*clear_color)(GLfloat,GLfloat,GLfloat,GLfloat)=(void (*)(GLfloat,GLfloat,GLfloat,GLfloat))GLF(glClearColor);
    void (*clear)(GLbitfield)=(void (*)(GLbitfield))GLF(glClear);
    void (*getf)(GLenum,GLfloat *)=(void (*)(GLenum,GLfloat *))GLF(glGetFloatv);
    GLint fbo=0, box[4]; GLfloat cc[4]; GLboolean mask[4];
    cg.GetIntegerv(GL_FRAMEBUFFER_BINDING,&fbo); cg.GetIntegerv(GL_SCISSOR_BOX,box);
    getf(GL_COLOR_CLEAR_VALUE,cc); cg.GetBooleanv(GL_COLOR_WRITEMASK,mask);
    GLboolean sc=cg.IsEnabled(GL_SCISSOR_TEST);
    GLint rfbo=0;
    cg.GetIntegerv(GL_READ_FRAMEBUFFER_BINDING,&rfbo);
    cg.BindFramebuffer(GL_FRAMEBUFFER,0);
    cg.ColorMask(1,1,1,1);
    cg.Disable(GL_SCISSOR_TEST);
    clear_color(0.06f,0.05f,0.08f,1); clear(GL_COLOR_BUFFER_BIT);
    if (bg_fbo) {
        /* cover: crop the image to the screen's aspect, centred */
        int sw=bg_w, sh=bg_h;
        if ((long long)bg_w*height>(long long)bg_h*width) sw=(int)((long long)bg_h*width/height);
        else sh=(int)((long long)bg_w*height/width);
        int sx=(bg_w-sw)/2, sy=(bg_h-sh)/2;
        cg.BindFramebuffer(GL_READ_FRAMEBUFFER,bg_fbo);
        /* the image's first row is its top: flip into GL's bottom-up screen */
        ((void (*)(GLint,GLint,GLint,GLint,GLint,GLint,GLint,GLint,GLbitfield,GLenum))GLF(glBlitFramebuffer))
            (sx,sy,sx+sw,sy+sh,0,height,width,0,GL_COLOR_BUFFER_BIT,GL_LINEAR);
        cg.BindFramebuffer(GL_READ_FRAMEBUFFER,0);
    }
    cg.Enable(GL_SCISSOR_TEST);
    int bw=width*6/10, bh=height/36, x=(width-bw)/2, y=height/5;
    int fill=(int)((long long)(bw-8)*done/total);
    scissor(x,y,bw,bh); clear_color(0.92f,0.92f,0.95f,1); clear(GL_COLOR_BUFFER_BIT);            /* frame */
    scissor(x+3,y+3,bw-6,bh-6); clear_color(0.10f,0.09f,0.13f,1); clear(GL_COLOR_BUFFER_BIT);   /* track */
    if (fill>0) { scissor(x+4,y+4,fill,bh-8); clear_color(0.98f,0.75f,0.20f,1); clear(GL_COLOR_BUFFER_BIT); }
    scissor(box[0],box[1],box[2],box[3]);
    if (!sc) cg.Disable(GL_SCISSOR_TEST);
    clear_color(cc[0],cc[1],cc[2],cc[3]);
    cg.ColorMask(mask[0],mask[1],mask[2],mask[3]);
    cg.BindFramebuffer(GL_FRAMEBUFFER,(GLuint)fbo);
    cg.BindFramebuffer(GL_READ_FRAMEBUFFER,(GLuint)rfbo);
}

void *gm_gl_override(const char *name) {
    if (!name) return NULL;
    if (!strcmp(name,"glGetString")) return (void *)gl_get_string;
    if (!strcmp(name,"glCompressedTexImage2D")) return (void *)gl_comp_tex;
    if (!strcmp(name,"glCompressedTexSubImage2D")) return (void *)gl_comp_sub;
    if (!strcmp(name,"glCompileShader")) { if (!real_compile) real_compile=(ShaderFn)eglGetProcAddress(name); return (void *)gl_compile; }
    if (!strcmp(name,"glLinkProgram")) { if (!real_link) real_link=(ShaderFn)eglGetProcAddress(name); return (void *)gl_link; }
    if (!strcmp(name,"glTexImage2D")) { if (!real_tex_image2) real_tex_image2=(TexImageFn)eglGetProcAddress(name); return (void *)gl_tex_image; }
    return NULL;
}
void *gmEglGetProcAddress(const char *name) {
    void *o=gm_gl_override(name);
    return o ? o : (void *)eglGetProcAddress(name);
}
#endif
