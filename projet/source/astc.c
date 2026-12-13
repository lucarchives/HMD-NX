/* ASTC LDR 2D decoder (Khronos Data Format spec, chapter "ASTC"), for the
 * runner's texture pages when the GPU driver does not expose ASTC. Decodes
 * 128-bit blocks of any 2D footprint up to 12x12 into RGBA8. HDR endpoint
 * modes and reserved encodings decode to the spec's error colour
 * (magenta). */
#include "astc.h"
#include <string.h>

typedef struct { uint8_t b[16]; } Block;
static uint32_t bits(const uint8_t *p,int start,int count) {
    uint32_t v=0;
    for (int i=0;i<count;++i) {
        int k=start+i;
        if (k>=128) break;       /* partial trit/quint groups read past the end */
        v|=(uint32_t)((p[k>>3]>>(k&7))&1)<<i;
    }
    return v;
}

/* ---- integer sequence encoding ---------------------------------------- */
/* Quantization levels of range index 0..20. */
static const struct { uint8_t trits, quints, nbits; } ranges[21]={
    {0,0,1},{1,0,0},{0,0,2},{0,1,0},{1,0,1},{0,0,3},{0,1,1},{1,0,2},{0,0,4},{0,1,2},{1,0,3},
    {0,0,5},{0,1,3},{1,0,4},{0,0,6},{0,1,4},{1,0,5},{0,0,7},{0,1,5},{1,0,6},{0,0,8}};
static int ise_bits(int range,int count) {
    int n=ranges[range].nbits*count;
    if (ranges[range].trits) n+=(8*count+4)/5;
    if (ranges[range].quints) n+=(7*count+2)/3;
    return n;
}
static void trits_of(uint32_t T,int t[5]) {
    uint32_t C;
    #define B(x,hi,lo) (((x)>>(lo))&((1u<<((hi)-(lo)+1))-1))
    if (B(T,4,2)==7) { C=(B(T,7,5)<<2)|B(T,1,0); t[4]=2; t[3]=2; }
    else {
        C=B(T,4,0);
        if (B(T,6,5)==3) { t[4]=2; t[3]=(int)B(T,7,7); }
        else { t[4]=(int)B(T,7,7); t[3]=(int)B(T,6,5); }
    }
    if (B(C,1,0)==3) { t[2]=2; t[1]=(int)B(C,4,4); t[0]=(int)((B(C,3,3)<<1)|(B(C,2,2)&~B(C,3,3)&1)); }
    else if (B(C,3,2)==3) { t[2]=2; t[1]=2; t[0]=(int)B(C,1,0); }
    else { t[2]=(int)B(C,4,4); t[1]=(int)B(C,3,2); t[0]=(int)((B(C,1,1)<<1)|(B(C,0,0)&~B(C,1,1)&1)); }
}
static void quints_of(uint32_t Q,int q[3]) {
    if (B(Q,2,1)==3 && B(Q,6,5)==0) {
        q[2]=(int)((B(Q,0,0)<<2)|((B(Q,4,4)&~B(Q,0,0)&1)<<1)|(B(Q,3,3)&~B(Q,0,0)&1));
        q[1]=4; q[0]=4;
        return;
    }
    uint32_t C;
    if (B(Q,2,1)==3) { q[2]=4; C=(B(Q,4,3)<<3)|((~B(Q,6,5)&3)<<1)|B(Q,0,0); }
    else { q[2]=(int)B(Q,6,5); C=B(Q,4,0); }
    if (B(C,2,0)==5) { q[1]=4; q[0]=(int)B(C,4,3); }
    else { q[1]=(int)B(C,4,3); q[0]=(int)B(C,2,0); }
    #undef B
}
/* Decodes count values; each out[i] = (trit or quint) << nbits | bits,
 * and m[i] keeps the plain bits for unquantization. */
static void ise_decode(const uint8_t *data,int start,int range,int count,int *value,int *m,int *tq) {
    int nb=ranges[range].nbits, pos=start;
    if (ranges[range].trits) {
        for (int i=0;i<count;i+=5) {
            int mm[5]={0}; uint32_t T=0;
            static const int tb[5]={2,2,1,2,1};
            for (int k=0;k<5;++k) {
                mm[k]=(int)bits(data,pos,nb); pos+=nb;
                T|=bits(data,pos,tb[k])<<(k==0 ? 0 : k==1 ? 2 : k==2 ? 4 : k==3 ? 5 : 7);
                pos+=tb[k];
            }
            int t[5]; trits_of(T,t);
            for (int k=0;k<5 && i+k<count;++k) { m[i+k]=mm[k]; tq[i+k]=t[k]; value[i+k]=(t[k]<<nb)|mm[k]; }
        }
    } else if (ranges[range].quints) {
        for (int i=0;i<count;i+=3) {
            int mm[3]={0}; uint32_t Q=0;
            static const int qb[3]={3,2,2};
            for (int k=0;k<3;++k) {
                mm[k]=(int)bits(data,pos,nb); pos+=nb;
                Q|=bits(data,pos,qb[k])<<(k==0 ? 0 : k==1 ? 3 : 5);
                pos+=qb[k];
            }
            int q[3]; quints_of(Q,q);
            for (int k=0;k<3 && i+k<count;++k) { m[i+k]=mm[k]; tq[i+k]=q[k]; value[i+k]=(q[k]<<nb)|mm[k]; }
        }
    } else {
        for (int i=0;i<count;++i) { m[i]=(int)bits(data,pos,nb); tq[i]=0; value[i]=m[i]; pos+=nb; }
    }
}

/* ---- unquantization ------------------------------------------------------ */
static int replicate(int v,int from,int to) {
    int out=0, have=0;
    while (have<to) { int take=from<to-have ? from : to-have; out=(out<<take)|(v>>(from-take)); have+=take; }
    return out;
}
static int unquant_color(int range,int m,int d) {
    int nb=ranges[range].nbits;
    if (!ranges[range].trits && !ranges[range].quints) return replicate(m,nb,8);
    int A=(m&1) ? 0x1ff : 0, B=0, C=0;
    int b=m>>1;
    if (ranges[range].trits) switch (nb) {
        case 1: C=204; break;
        case 2: B=(b<<8)|(b<<4)|(b<<2)|(b<<1); C=93; break;
        case 3: B=((b>>1)<<8)|((b&1)<<7)|((b>>1)<<3)|((b&1)<<2)|((b>>1)<<1)|(b&1); C=44; break;
        case 4: B=(b<<6)|b; C=22; break;
        case 5: B=(b<<5)|(b>>2); C=11; break;
        case 6: B=(b<<4)|(b>>4); C=5; break;
    } else switch (nb) {
        case 1: C=113; break;
        case 2: B=(b<<8)|(b<<3)|(b<<2); C=54; break;
        case 3: B=(b<<7)|(b<<1)|(b>>1); C=26; break;
        case 4: B=(b<<6)|(b>>1); C=13; break;
        case 5: B=(b<<5)|(b>>3); C=6; break;
    }
    int T=d*C+B;
    T^=A;
    return (A&0x80)|(T>>2);
}
static int unquant_weight(int range,int m,int d) {
    int nb=ranges[range].nbits, T;
    if (!ranges[range].trits && !ranges[range].quints) T=replicate(m,nb,6);
    else if (nb==0) {
        static const int t3[3]={0,32,63}, q5[5]={0,16,32,47,63};
        T=ranges[range].trits ? t3[d] : q5[d];
    } else {
        int A=(m&1) ? 0x7f : 0, B=0, C=0, b=m>>1;
        if (ranges[range].trits) switch (nb) {
            case 1: C=50; break;
            case 2: B=(b<<6)|(b<<2)|b; C=23; break;
            case 3: B=(b<<5)|b; C=11; break;
        } else switch (nb) {
            case 1: C=28; break;
            case 2: B=(b<<6)|(b<<1); C=13; break;
        }
        T=d*C+B; T^=A; T=(A&0x20)|(T>>2);
    }
    return T>32 ? T+1 : T;
}

/* ---- partitions ------------------------------------------------------------ */
static uint32_t hash52(uint32_t p) {
    p^=p>>15; p-=p<<17; p+=p<<7; p+=p<<4; p^=p>>5; p+=p<<16; p^=p>>7; p^=p>>3; p^=p<<6; p^=p>>17;
    return p;
}
static int select_partition(int seed,int x,int y,int count,int small) {
    if (small) { x<<=1; y<<=1; }
    seed+=(count-1)*1024;
    uint32_t r=hash52((uint32_t)seed);
    int s[13];
    s[1]=r&0xf; s[2]=(r>>4)&0xf; s[3]=(r>>8)&0xf; s[4]=(r>>12)&0xf; s[5]=(r>>16)&0xf; s[6]=(r>>20)&0xf;
    s[7]=(r>>24)&0xf; s[8]=(r>>28)&0xf; s[9]=(r>>18)&0xf; s[10]=(r>>22)&0xf; s[11]=(r>>26)&0xf;
    s[12]=((r>>30)|(r<<2))&0xf;
    for (int i=1;i<=12;++i) s[i]*=s[i];
    int sh1,sh2;
    if (seed&1) { sh1=(seed&2) ? 4 : 5; sh2=count==3 ? 6 : 5; }
    else { sh1=count==3 ? 6 : 5; sh2=(seed&2) ? 4 : 5; }
    int sh3=(seed&0x10) ? sh1 : sh2;
    s[1]>>=sh1; s[2]>>=sh2; s[3]>>=sh1; s[4]>>=sh2; s[5]>>=sh1; s[6]>>=sh2; s[7]>>=sh1; s[8]>>=sh2;
    s[9]>>=sh3; s[10]>>=sh3; s[11]>>=sh3; s[12]>>=sh3;
    int a=(int)((s[1]*x+s[2]*y+(r>>14))&0x3f);
    int b=(int)((s[3]*x+s[4]*y+(r>>10))&0x3f);
    int c=(int)((s[5]*x+s[6]*y+(r>>6))&0x3f);
    int d=(int)((s[7]*x+s[8]*y+(r>>2))&0x3f);
    if (count<4) d=0;
    if (count<3) c=0;
    if (a>=b && a>=c && a>=d) return 0;
    if (b>=c && b>=d) return 1;
    if (c>=d) return 2;
    return 3;
}

/* ---- endpoints ---------------------------------------------------------------- */
static int clamp255(int v) { return v<0 ? 0 : v>255 ? 255 : v; }
static void bit_transfer_signed(int *a,int *b) {
    *b>>=1; *b|=*a&0x80; *a>>=1; *a&=0x3f; if (*a&0x20) *a-=0x40;
}
static void set(int *e,int r,int g,int b,int a) { e[0]=clamp255(r); e[1]=clamp255(g); e[2]=clamp255(b); e[3]=clamp255(a); }
static void blue_contract(int *e,int r,int g,int b,int a) { set(e,(r+b)>>1,(g+b)>>1,b,a); }
/* Returns 0 for HDR modes (error colour). */
static int endpoints(int mode,const int *v,int *e0,int *e1) {
    int a,b,c,d;
    switch (mode) {
    case 0: set(e0,v[0],v[0],v[0],255); set(e1,v[1],v[1],v[1],255); return 1;
    case 1: { int l0=(v[0]>>2)|(v[1]&0xc0), l1=l0+(v[1]&0x3f); if (l1>255) l1=255;
              set(e0,l0,l0,l0,255); set(e1,l1,l1,l1,255); return 1; }
    case 4: set(e0,v[0],v[0],v[0],v[2]); set(e1,v[1],v[1],v[1],v[3]); return 1;
    case 5: a=v[1]; b=v[0]; bit_transfer_signed(&a,&b); c=v[3]; d=v[2]; bit_transfer_signed(&c,&d);
            set(e0,b,b,b,d); set(e1,b+a,b+a,b+a,d+c); return 1;
    case 6: set(e0,(v[0]*v[3])>>8,(v[1]*v[3])>>8,(v[2]*v[3])>>8,255); set(e1,v[0],v[1],v[2],255); return 1;
    case 8: case 12: {
        int a0=mode==12 ? v[6] : 255, a1=mode==12 ? v[7] : 255;
        if (v[1]+v[3]+v[5]>=v[0]+v[2]+v[4]) { set(e0,v[0],v[2],v[4],a0); set(e1,v[1],v[3],v[5],a1); }
        else { blue_contract(e0,v[1],v[3],v[5],a1); blue_contract(e1,v[0],v[2],v[4],a0); }
        return 1;
    }
    case 9: case 13: {
        int w[8]; memcpy(w,v,sizeof(int)*(mode==13 ? 8 : 6));
        bit_transfer_signed(&w[1],&w[0]); bit_transfer_signed(&w[3],&w[2]); bit_transfer_signed(&w[5],&w[4]);
        int a0=255,a1=255;
        if (mode==13) { bit_transfer_signed(&w[7],&w[6]); a0=w[6]; a1=w[6]+w[7]; }
        if (w[1]+w[3]+w[5]>=0) { set(e0,w[0],w[2],w[4],a0); set(e1,w[0]+w[1],w[2]+w[3],w[4]+w[5],a1); }
        else { blue_contract(e0,w[0]+w[1],w[2]+w[3],w[4]+w[5],a1); blue_contract(e1,w[0],w[2],w[4],a0); }
        return 1;
    }
    case 10: set(e0,(v[0]*v[3])>>8,(v[1]*v[3])>>8,(v[2]*v[3])>>8,v[4]); set(e1,v[0],v[1],v[2],v[5]); return 1;
    default: return 0;
    }
}

/* ---- one block ------------------------------------------------------------------ */
static void fill(uint8_t *out,int stride,int bw,int bh,const uint8_t c[4]) {
    for (int y=0;y<bh;++y) for (int x=0;x<bw;++x) memcpy(out+y*stride+x*4,c,4);
}
static const uint8_t magenta[4]={255,0,255,255};
/* Decodes one block into out (bw x bh texels, stride bytes per row). */
void astc_decode_block(const uint8_t *data,int bw,int bh,uint8_t *out,int stride) {
    uint32_t mode=bits(data,0,11);
    if ((mode&0x1ff)==0x1fc) {          /* void extent: one constant colour */
        uint8_t c[4];
        if (mode&0x200) { fill(out,stride,bw,bh,magenta); return; }   /* HDR */
        for (int i=0;i<4;++i) c[i]=(uint8_t)(bits(data,64+16*i,16)>>8);
        fill(out,stride,bw,bh,c);
        return;
    }
    int gw,gh,dual=0,hp=0,r;
    if (mode&3) {
        r=(int)(((mode>>4)&1)|((mode&3)<<1));
        hp=(mode>>9)&1; dual=(mode>>10)&1;
        int A=(mode>>5)&3, Bb=(mode>>7)&3;
        switch ((mode>>2)&3) {
        case 0: gw=Bb+4; gh=A+2; break;
        case 1: gw=Bb+8; gh=A+2; break;
        case 2: gw=A+2; gh=Bb+8; break;
        default:
            if ((mode>>8)&1) { gw=((mode>>7)&1)+2; gh=A+2; }
            else { gw=A+2; gh=((mode>>7)&1)+6; }
        }
    } else {
        r=(int)(((mode>>4)&1)|(((mode>>2)&3)<<1));
        if (!((mode>>2)&3)) { fill(out,stride,bw,bh,magenta); return; }   /* reserved */
        hp=(mode>>9)&1; dual=(mode>>10)&1;
        int A=(mode>>5)&3, Bb=(mode>>9)&3;
        switch ((mode>>7)&3) {
        case 0: gw=12; gh=A+2; break;
        case 1: gw=A+2; gh=12; break;
        case 2: gw=A+6; gh=Bb+6; dual=0; hp=0; break;
        default:
            if (A==0) { gw=6; gh=10; } else if (A==1) { gw=10; gh=6; }
            else { fill(out,stride,bw,bh,magenta); return; }
        }
    }
    if (r<2) { fill(out,stride,bw,bh,magenta); return; }
    /* ranges[] index: 2,3,4,5,6,8 levels (hp=0) or 10,12,16,20,24,32 (hp=1). */
    int wr=(hp ? 6 : 0)+r-2;
    int planes=dual ? 2 : 1, nweights=gw*gh*planes;
    if (gw>bw || gh>bh || nweights>64) { fill(out,stride,bw,bh,magenta); return; }
    int wbits=ise_bits(wr,nweights);
    if (wbits<24 || wbits>96) { fill(out,stride,bw,bh,magenta); return; }
    int parts=(int)bits(data,11,2)+1;
    if (dual && parts==4) { fill(out,stride,bw,bh,magenta); return; }

    int cem[4], below=128-wbits, color_start;
    if (parts==1) { cem[0]=(int)bits(data,13,4); color_start=17; }
    else {
        color_start=29;
        uint32_t low=bits(data,23,6), base=low&3;
        if (!base) { for (int i=0;i<parts;++i) cem[i]=(int)((low>>2)&0xf); }
        else {
            int extra=3*parts-4;
            below-=extra;
            uint32_t et=low|(bits(data,below,extra)<<6);
            uint32_t cls=base-1;
            for (int i=0;i<parts;++i) cem[i]=(int)((((et>>(2+i))&1)+cls)<<2);
            for (int i=0;i<parts;++i) cem[i]|=(int)((et>>(2+parts+2*i))&3);
        }
    }
    int ccs=-1;
    if (dual) { below-=2; ccs=(int)bits(data,below,2); }
    int nvalues=0;
    for (int i=0;i<parts;++i) nvalues+=2*((cem[i]>>2)+1);
    int color_bits=below-color_start;
    if (nvalues>18 || color_bits<(13*nvalues+4)/5) { fill(out,stride,bw,bh,magenta); return; }
    int crange=-1;
    for (int k=20;k>=4;--k) if (ise_bits(k,nvalues)<=color_bits) { crange=k; break; }
    if (crange<0) { fill(out,stride,bw,bh,magenta); return; }
    int vals[18],m[18],d[18],cv[18];
    ise_decode(data,color_start,crange,nvalues,vals,m,d);
    for (int i=0;i<nvalues;++i) cv[i]=unquant_color(crange,m[i],d[i]);

    /* Weights: stored from bit 127 downwards, read on the reversed block. */
    uint8_t rev[16];
    for (int i=0;i<16;++i) { uint64_t b=data[15-i]; rev[i]=(uint8_t)((((b*0x0802u)&0x22110u)|((b*0x8020u)&0x88440u))*0x10101u>>16); }
    int wv[64],wm[64],wd[64],w[64];
    ise_decode(rev,0,wr,nweights,wv,wm,wd);
    for (int i=0;i<nweights;++i) w[i]=unquant_weight(wr,wm[i],wd[i]);

    int e[4][2][4], ok=1, vi=0;
    for (int i=0;i<parts;++i) {
        ok&=endpoints(cem[i],cv+vi,e[i][0],e[i][1]);
        vi+=2*((cem[i]>>2)+1);
    }
    if (!ok) { fill(out,stride,bw,bh,magenta); return; }
    int seed=parts>1 ? (int)bits(data,13,10) : 0, small=bw*bh<31;
    int ds=(1024+bw/2)/(bw-1), dt=(1024+bh/2)/(bh-1);
    for (int y=0;y<bh;++y) for (int x=0;x<bw;++x) {
        int p=parts>1 ? select_partition(seed,x,y,parts,small) : 0;
        int pw[2];
        int gs=((ds*x)*(gw-1)+32)>>6, gt=((dt*y)*(gh-1)+32)>>6;
        int js=gs>>4, fs=gs&0xf, jt=gt>>4, ft=gt&0xf;
        int w11=(fs*ft+8)>>4, w10=ft-w11, w01=fs-w11, w00=16-fs-ft+w11;
        for (int pl=0;pl<planes;++pl) {
            int v0=js+jt*gw;
            #define W(i) ((i)<gw*gh ? w[(i)*planes+pl] : 0)
            pw[pl]=(w00*W(v0)+w01*W(v0+1)+w10*W(v0+gw)+w11*W(v0+gw+1)+8)>>4;
            #undef W
        }
        uint8_t *px=out+y*stride+x*4;
        for (int c=0;c<4;++c) {
            int wt=dual && c==ccs ? pw[1] : pw[0];
            int c0=e[p][0][c]*257, c1=e[p][1][c]*257;
            int v=(c0*(64-wt)+c1*wt+32)>>6;
            px[c]=(uint8_t)(v>>8);
        }
    }
}

int astc_footprint(uint32_t format,int *bw,int *bh) {
    static const uint8_t dims[14][2]={{4,4},{5,4},{5,5},{6,5},{6,6},{8,5},{8,6},{8,8},{10,5},{10,6},{10,8},{10,10},{12,10},{12,12}};
    uint32_t i;
    if (format>=0x93b0 && format<=0x93bd) i=format-0x93b0;
    else if (format>=0x93d0 && format<=0x93dd) i=format-0x93d0;
    else return 0;
    *bw=dims[i][0]; *bh=dims[i][1];
    return 1;
}
size_t astc_size(int w,int h,int bw,int bh) {
    return (size_t)((w+bw-1)/bw)*(size_t)((h+bh-1)/bh)*16;
}
/* Decodes block rows [by0,by1) into rgba, whose first row is texel row
 * by0*bh (rows past h are dropped). */
void astc_decode_rows(const uint8_t *data,int w,int h,int bw,int bh,int by0,int by1,uint8_t *rgba) {
    int bx=(w+bw-1)/bw;
    uint8_t tmp[12*12*4];
    for (int j=by0;j<by1;++j) for (int i=0;i<bx;++i) {
        astc_decode_block(data+((size_t)j*bx+i)*16,bw,bh,tmp,bw*4);
        int cw=w-i*bw<bw ? w-i*bw : bw, ch=h-j*bh<bh ? h-j*bh : bh;
        for (int y=0;y<ch;++y)
            memcpy(rgba+(((size_t)((j-by0)*bh+y))*w+(size_t)i*bw)*4,tmp+y*bw*4,(size_t)cw*4);
    }
}
void astc_decode_image(const uint8_t *data,int w,int h,int bw,int bh,uint8_t *rgba) {
    astc_decode_rows(data,w,h,bw,bh,0,(h+bh-1)/bh,rgba);
}

/* ---- BC3 (DXT5) encoder ---------------------------------------------------
 * Fast bounding-box encoder for the software ASTC path: the driver takes
 * S3TC, which keeps a 4096x4096 page at 16 MB instead of 64 MB of RGBA. */
static uint16_t to565(int r,int g,int b) { return (uint16_t)(((r*31+127)/255)<<11|((g*63+127)/255)<<5|((b*31+127)/255)); }
static void from565(uint16_t c,int *rgb) {
    int r=c>>11, g=(c>>5)&63, b=c&31;
    rgb[0]=(r<<3)|(r>>2); rgb[1]=(g<<2)|(g>>4); rgb[2]=(b<<3)|(b>>2);
}
static void bc3_block(const uint8_t px[16][4],uint8_t *out) {
    /* alpha: 8-value mode, a0 = max > a1 = min */
    int amin=255, amax=0;
    for (int i=0;i<16;++i) { if (px[i][3]<amin) amin=px[i][3]; if (px[i][3]>amax) amax=px[i][3]; }
    uint64_t abits=0;
    if (amax>amin) {
        int span=amax-amin;
        for (int i=0;i<16;++i) {
            int p=((px[i][3]-amin)*7+span/2)/span;          /* 0 = min .. 7 = max */
            uint64_t idx=p==7 ? 0 : p==0 ? 1 : (uint64_t)(8-p);
            abits|=idx<<(3*i);
        }
    }
    out[0]=(uint8_t)amax; out[1]=(uint8_t)amin;
    for (int i=0;i<6;++i) out[2+i]=(uint8_t)(abits>>(8*i));
    /* colour: bounding box of the visible texels, inset by 1/16 */
    int lo[3]={255,255,255}, hi[3]={0,0,0}, seen=0;
    for (int pass=0;pass<2 && !seen;++pass)
        for (int i=0;i<16;++i) {
            if (!pass && px[i][3]<8) continue;
            ++seen;
            for (int c=0;c<3;++c) { if (px[i][c]<lo[c]) lo[c]=px[i][c]; if (px[i][c]>hi[c]) hi[c]=px[i][c]; }
        }
    for (int c=0;c<3;++c) { int in=(hi[c]-lo[c])>>4; lo[c]+=in; hi[c]-=in; }
    uint16_t c0=to565(hi[0],hi[1],hi[2]), c1=to565(lo[0],lo[1],lo[2]);
    uint32_t cbits=0;
    if (c0<c1) { uint16_t t=c0; c0=c1; c1=t; }
    if (c0!=c1) {
        int e0[3],e1[3]; from565(c0,e0); from565(c1,e1);
        int d[3]={e0[0]-e1[0],e0[1]-e1[1],e0[2]-e1[2]};
        int dd=d[0]*d[0]+d[1]*d[1]+d[2]*d[2];
        static const uint32_t map[4]={1,3,2,0};          /* position from c1 -> index */
        for (int i=0;i<16;++i) {
            int t=(px[i][0]-e1[0])*d[0]+(px[i][1]-e1[1])*d[1]+(px[i][2]-e1[2])*d[2];
            int q=dd ? (t*3+dd/2)/dd : 0;
            q=q<0 ? 0 : q>3 ? 3 : q;
            cbits|=map[q]<<(2*i);
        }
    }
    out[8]=(uint8_t)c0; out[9]=(uint8_t)(c0>>8); out[10]=(uint8_t)c1; out[11]=(uint8_t)(c1>>8);
    for (int i=0;i<4;++i) out[12+i]=(uint8_t)(cbits>>(8*i));
}
void bc3_encode_row(const uint8_t *rgba,int w,uint8_t *out) {
    uint8_t px[16][4];
    for (int x=0;x<w;x+=4) {
        for (int y=0;y<4;++y) memcpy(px[y*4],rgba+((size_t)y*w+x)*4,16);
        bc3_block((const uint8_t (*)[4])px,out);
        out+=16;
    }
}
