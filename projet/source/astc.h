#pragma once
#include <stddef.h>
#include <stdint.h>
/* ASTC LDR 2D decoding to RGBA8 (astc.c). */
int astc_footprint(uint32_t gl_format,int *bw,int *bh);   /* 0 if not ASTC */
size_t astc_size(int w,int h,int bw,int bh);
void astc_decode_block(const uint8_t *block,int bw,int bh,uint8_t *out,int stride);
void astc_decode_rows(const uint8_t *data,int w,int h,int bw,int bh,int by0,int by1,uint8_t *rgba);
void astc_decode_image(const uint8_t *data,int w,int h,int bw,int bh,uint8_t *rgba);
/* BC3 (DXT5) encoding of a w x 4 RGBA strip, w a multiple of 4; writes w*4 bytes. */
void bc3_encode_row(const uint8_t *rgba,int w,uint8_t *out);
