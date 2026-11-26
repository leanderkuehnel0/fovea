/*
 * main: a still's EXIF values (main_exif.c), pure arithmetic and text for the simulator test
 * (tests/sim/main/test_main_exif_px.c). No libc: the plugin and the simulator share it.
 *
 * Focal lengths are in tenths of a mm, f-numbers in hundredths (f/1.8 = 180). EXIF's
 * MaxApertureValue and the Olympus maker note's apertures are APEX, Av = 2 log2(N), stored as
 * 256 x Av (f/2 = 512).
 */
#ifndef _MAIN_EXIF_PX_H
#define _MAIN_EXIF_PX_H

#include <stdint.h>

/* 256 x Av for f-number f100 / 100, rounded; 0 below f/1 (EXIF's unsigned rational). */
uint32_t main_exif_apex256(uint32_t f100);
/* p[0..7]: num, den as little-endian u32 (an EXIF rational). */
void main_exif_rational(uint8_t *p, uint32_t num, uint32_t den);
/* p[0..1]: v as little-endian u16. */
void main_exif_u16(uint8_t *p, uint32_t v);
/* p[0..n-1]: s, cut to n - 1 characters, then pad up to n - 1, then a NUL. */
void main_exif_text(uint8_t *p, uint32_t n, const char *s, char pad);
/* The lens name for the maker note: "Manual 50mm F1.8" (f100 0: no aperture), at most n - 1
   characters and a NUL in out; its length. */
uint32_t main_exif_lens_name(char *out, uint32_t n, uint32_t focal10, uint32_t f100);
/* The film look for ImageDescription: label, with " 70%" when pct is below 100; its length. */
uint32_t main_exif_look_name(char *out, uint32_t n, const char *label, uint32_t pct);

#endif
