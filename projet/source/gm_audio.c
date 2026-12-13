/* AudioTrack (streaming mode) on audout. write() converts to 48 kHz
 * stereo s16 with a linear resampler and blocks while every output buffer
 * is queued, which paces OpenAL's mixer thread as on a phone. */
#include "gm_audio.h"
#include "diag.h"
#include <stdlib.h>
#include <string.h>
#include <time.h>
#ifdef __SWITCH__
#include <switch.h>
#endif

enum { OUT_RATE=48000, FRAMES=1024, BUFFERS=4, ENC_PCM16=2, ENC_FLOAT=4, CH_MONO=4, CH_STEREO=12 };
typedef struct {
    int rate, channels, encoding, playing;
    double pos;              /* resampler position in input frames */
    float last[2];           /* previous input frame */
#ifdef __SWITCH__
    AudioOutBuffer out[BUFFERS];
    AudioOutBuffer *cur;     /* buffer being filled (fill frames so far) */
#endif
    int queued, fill, started;
    uint64_t written;
} Track;

static int channels_of(int cfg) { return cfg==CH_MONO || cfg==2 ? 1 : 2; }
int gm_audio_min_buffer(int rate,int cfg,int enc) {
    int bytes=enc==ENC_FLOAT ? 4 : 2;
    (void)rate;
    return 2048*channels_of(cfg)*bytes;
}
void *gm_audio_track_new(int rate,int cfg,int enc,int buffer_bytes) {
    diag_log("AUDIOTRACK_NEW rate=%d config=%d encoding=%d buffer=%d",rate,cfg,enc,buffer_bytes);
    if (rate<8000 || rate>192000 || (enc!=ENC_PCM16 && enc!=ENC_FLOAT)) return NULL;
    Track *t=calloc(1,sizeof *t);
    if (!t) return NULL;
    t->rate=rate; t->channels=channels_of(cfg); t->encoding=enc;
#ifdef __SWITCH__
    size_t size=(FRAMES*4+0xfff)&~(size_t)0xfff;
    for (int i=0;i<BUFFERS;++i) {
        t->out[i].buffer=aligned_alloc(0x1000,size);
        if (!t->out[i].buffer) { for (int k=0;k<i;++k) free(t->out[k].buffer); free(t); return NULL; }
        memset(t->out[i].buffer,0,size);
        t->out[i].buffer_size=size;
        t->out[i].data_size=FRAMES*4;
    }
#endif
    return t;
}
int gm_audio_rate(void *p) { Track *t=p; return t ? t->rate : 0; }
#ifdef __SWITCH__
static int audout_ready;
static void start_audout(void) {
    if (audout_ready) return;
    Result rc=audoutInitialize();
    if (R_SUCCEEDED(rc)) rc=audoutStartAudioOut();
    audout_ready=R_SUCCEEDED(rc) ? 1 : -1;
    diag_log("AUDOUT_START rc=0x%x rate=%u channels=%u",rc,audoutGetSampleRate(),audoutGetChannelCount());
}
/* Returns a free output buffer, waiting for audout when all are queued. */
static AudioOutBuffer *free_buffer(Track *t) {
    if (t->queued<BUFFERS) return &t->out[t->queued];
    AudioOutBuffer *released=NULL; u32 count=0;
    while (!released) {
        if (R_FAILED(audoutWaitPlayFinish(&released,&count,200000000ULL))) return NULL;
    }
    return released;
}
#endif
static float sample(const Track *t,const uint8_t *data,int64_t frame,int ch) {
    int c=t->channels==1 ? 0 : ch;
    if (t->encoding==ENC_FLOAT) { float v; memcpy(&v,data+((size_t)frame*t->channels+c)*4,4); return v; }
    int16_t v; memcpy(&v,data+((size_t)frame*t->channels+c)*2,2); return v/32768.0f;
}
static int16_t clamp16(float v) { v*=32767.0f; return (int16_t)(v>32767.0f ? 32767 : v<-32768.0f ? -32768 : v); }
int gm_audio_track_write(void *p,const uint8_t *data,int32_t bytes) {
    Track *t=p;
    if (!t) return -3;
    int frame_bytes=t->channels*(t->encoding==ENC_FLOAT ? 4 : 2);
    int64_t frames=bytes/frame_bytes;
    if (!t->written) diag_log("AUDIOTRACK_FIRST_WRITE bytes=%d playing=%d",bytes,t->playing);
    t->written+=(uint64_t)bytes;
#ifdef __SWITCH__
    if (audout_ready>0 && t->playing) {
        double step=(double)t->rate/OUT_RATE;
        if (!t->cur) t->cur=free_buffer(t);
        AudioOutBuffer *cur=t->cur;
        while (cur && t->pos<frames) {
            int64_t i=(int64_t)t->pos;
            float f=(float)(t->pos-(double)i);
            int16_t *dst=(int16_t *)cur->buffer+2*t->fill;
            for (int c=0;c<2;++c) {
                float a=i==0 ? t->last[c] : sample(t,data,i-1,c);
                float b=sample(t,data,i,c);
                dst[c]=clamp16(a+(b-a)*f);
            }
            ++t->fill;
            t->pos+=step;
            if (t->fill==FRAMES) {
                if (cur==&t->out[t->queued] && t->queued<BUFFERS) ++t->queued;
                audoutAppendAudioOutBuffer(cur);
                t->fill=0;
                cur=t->cur=free_buffer(t);
            }
        }
        if (frames>0) for (int c=0;c<2;++c) t->last[c]=sample(t,data,frames-1,c);
        t->pos-=(double)frames;
        return bytes;
    }
#endif
    /* No output: keep the mixer's pace. */
    struct timespec d={0,(long)(frames*1000000000LL/t->rate)};
    nanosleep(&d,NULL);
    return bytes;
}
void gm_audio_track_play(void *p) {
    Track *t=p;
    if (!t) return;
#ifdef __SWITCH__
    start_audout();
#endif
    if (!t->playing) diag_log("AUDIOTRACK_PLAY rate=%d channels=%d",t->rate,t->channels);
    t->playing=1;
}
void gm_audio_track_stop(void *p) { Track *t=p; if (t) t->playing=0; }
void gm_audio_track_release(void *p) {
    Track *t=p;
    if (!t) return;
    t->playing=0;
#ifdef __SWITCH__
    for (int i=0;i<t->queued;++i) {
        AudioOutBuffer *released=NULL; u32 count=0;
        audoutWaitPlayFinish(&released,&count,100000000ULL);
    }
    for (int i=0;i<BUFFERS;++i) free(t->out[i].buffer);
#endif
    diag_log("AUDIOTRACK_RELEASE written=%llu",(unsigned long long)t->written);
    free(t);
}
