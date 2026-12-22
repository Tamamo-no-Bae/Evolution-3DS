/* Smacker decoder (rt/smacker.c) */
#pragma once
#include <stdint.h>
#include <stdio.h>

typedef struct SmkFile SmkFile;
SmkFile *smk_open(FILE *f);                       /* takes ownership of f */
void smk_close(SmkFile *s);
void smk_info(SmkFile *s, uint32_t *w, uint32_t *h, uint32_t *frames, int *us_per_frame);
uint32_t smk_audio_rate(SmkFile *s, int *chans, int *bits);   /* track 0; 0 = none */
int smk_decode(SmkFile *s, uint32_t frame);       /* 1 = ok */
const uint8_t *smk_pixels(SmkFile *s);            /* w*h palette indices */
const uint8_t *smk_palette(SmkFile *s, int *changed);   /* 256 RGB triplets */
const int16_t *smk_audio(SmkFile *s, uint32_t *n);       /* interleaved samples of the last frame */
