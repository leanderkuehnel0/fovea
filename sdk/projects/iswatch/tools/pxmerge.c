/*
 * pxmerge: merges a pixel-shift capture of the iswatch plugin (sdk/docs/ibis.md 7.4, 7.7) into one
 * image at twice the width and height. A C port of pxmerge.py's default path (one shift per frame;
 * the Python's --field has no counterpart here).
 *
 *   cc -std=c11 -O2 -Wall -Wextra -o sdk/projects/iswatch/tools/build/pxmerge \
 *      sdk/projects/iswatch/tools/pxmerge.c -lm -lpthread -lz
 *   sdk/projects/iswatch/tools/build/pxmerge SHOT1.JPG ... SHOT16.JPG -o merged.png
 *   sdk/projects/iswatch/tools/build/pxmerge --selftest
 *
 * Options: -o OUT (default pxmerge.png; .ppm writes binary PPM, anything else PNG), --search PX
 * (default 3), --plan NAME (the plugin's plan: pixel4, burst8, grid5 or grid3; default by the number
 * of shots, 4 pixel4, 8 burst8 and 16 grid5), --steps "x,y x,y ..." (stage offsets per frame in steps, instead of
 * a plan), --scale S (2 .. 4, default 2: output S W x S H, its (X, Y) at frame 1's (X / S, Y / S)),
 * --pixfrac P (drizzle footprint, 0 < P <= 1, default 0.7), --threads N (default the online CPUs,
 * at most 16). S = 2 without --pixfrac is the bilinear splat of pxmerge.py; S >= 3 or --pixfrac
 * drizzles: each input pixel a square of side P * S output pixels at X = S (u - dx), weighted by its
 * overlap with each cell, the outputs streamed row by row (zlib PNG), so S = 4 at 4032x3024 needs
 * about 3.3 GB (the float32 sums), not more. Build with -lz as well.
 *
 * Same method as pxmerge.py: each frame registered against the first on 256 px tiles of the green
 * channel every 128 px (Hann-windowed cross-power correlation, the moving tile cut at the shift the
 * plan predicts, drift carried from frame to frame), the frame's shift the dominant cluster of the
 * tiles' shifts, then a bilinear splat onto a grid of twice the size, normalized, holes filled from
 * frame 1's bicubic. Differences: the sub-pixel peak is refined on two 17x17 grids (0.1 px, then
 * 0.01 px) instead of skimage's 100x upsampled DFT (the same 0.01 px resolution); the bicubic is
 * Catmull-Rom (scipy's order-3 spline in the Python); JPEGs are decoded by stb_image (PIL in the
 * Python), and all three outputs take OUT's extension (the Python writes -bicubic/-crop as .png).
 *
 * --selftest builds frames from a synthetic image at known offsets (pixel4 and grid5), runs the same
 * registration and merge in memory and checks the shifts (within 0.05 px) and the merge (RMS against
 * the ideal 2x image below 0.75 of the bicubic's), drizzles grid5 at 3x and 4x (at the 2x positions
 * an RMS below 0.6 of the bicubic's), then registers a band-limited image shifted by a non-grid
 * (5.63, -6.47) px (within 0.02 px). Exit 0 pass, 1 fail.
 */
#define _DEFAULT_SOURCE
#define _DARWIN_C_SOURCE
#include <complex.h>
#include <math.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>
#include <zlib.h>

#if defined(__clang__)
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Weverything"
#elif defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wunused-parameter"
#pragma GCC diagnostic ignored "-Wunused-variable"
#pragma GCC diagnostic ignored "-Wunused-but-set-variable"
#pragma GCC diagnostic ignored "-Wsign-compare"
#pragma GCC diagnostic ignored "-Wmissing-field-initializers"
#pragma GCC diagnostic ignored "-Wimplicit-fallthrough"
#pragma GCC diagnostic ignored "-Wtype-limits"
#pragma GCC diagnostic ignored "-Wmaybe-uninitialized"
#pragma GCC diagnostic ignored "-Wshift-negative-value"
#pragma GCC diagnostic ignored "-Wmisleading-indentation"
#pragma GCC diagnostic ignored "-Wcast-function-type"
#endif
#define STBI_ONLY_JPEG
#define STBI_ONLY_PNG
#define STBI_ONLY_PNM
#define STB_IMAGE_IMPLEMENTATION
#include "stb/stb_image.h"
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include "stb/stb_image_write.h"
#if defined(__clang__)
#pragma clang diagnostic pop
#elif defined(__GNUC__)
#pragma GCC diagnostic pop
#endif

#define PI 3.14159265358979323846
#define TILE 256		/* tile size and FFT length */
#define LOG2_TILE 8
#define STEP 128		/* tile grid pitch */
#define SHARP_MIN 1.0		/* tile sharpness below which a tile does not count */
#define RK 8			/* refinement grid: 2 * RK + 1 points per axis */
#define RN (2 * RK + 1)
#define FILL_K 0.02f		/* pulls cells with little weight toward the bicubic value */
#define DEFAULT_PIXFRAC 0.7	/* drizzle footprint side in input pixels, unless --pixfrac */
#define MAX_SCALE 4
#define MAX_THREADS 16

static const double px_per_step[2] = { 0.917, 0.88 };	/* ibis.md 7.3, 7.6: axis 1 (x), axis 2 (y) */
/* stage offsets per shot (steps, axis 1 and 2), as the plugin's plans (iswatch_plan.c) */
static const int plan4[4][2] = { { 0, 0 }, { 6, 0 }, { 6, 7 }, { 0, 7 } };
static int grid3[16][2];	/* the old 16-shot snake over {0,3,6,9}^2 (run 5), filled by plans_init() */
/* the retail mode's 8-frame burst: rows of axis 2 alternate (iswatch_plan.c isw_pos_burst8) */
static const int burst8[8][2] = {
	{ 0, 0 }, { 5, 3 }, { 10, 0 }, { -5, 3 }, { 5, 0 }, { 0, 3 }, { -5, 0 }, { 10, 3 },
};
static const int grid5[16][2] = {
	{ 0, 0 },  { 5, 0 },  { 10, 0 }, { -5, 0 }, { -5, 3 }, { 0, 3 },  { 5, 3 }, { 10, 3 },
	{ 10, 6 }, { 5, 6 },  { 0, 6 },	 { -5, 6 }, { -5, 9 }, { 10, 9 }, { 5, 9 }, { 0, 9 },
};

struct plan {
	const char *name;
	int n;
	const int (*steps)[2];
};

/* by --plan NAME; without it the first plan of the shots' number (4: pixel4, 8: burst8, 16: grid5) */
static const struct plan plans[] = {
	{ "pixel4", 4, plan4 },
	{ "burst8", 8, burst8 },
	{ "grid5", 16, grid5 },
	{ "grid3", 16, (const int (*)[2])grid3 },
};
#define NPLANS (int)(sizeof plans / sizeof plans[0])

static void plans_init(void)
{
	static const int g[4] = { 0, 3, 6, 9 };

	for (int j = 0; j < 4; j++)
		for (int i = 0; i < 4; i++) {
			grid3[j * 4 + i][0] = j % 2 == 0 ? g[i] : g[3 - i];
			grid3[j * 4 + i][1] = g[j];
		}
}

/* ---- images ---- */

struct img {
	int w, h;
	unsigned char *rgb;	/* w * h * 3 */
	bool owned;		/* free() it */
};

struct source {
	int n;
	char **paths;		/* files, or NULL */
	struct img *mem;	/* frames in memory (selftest), or NULL */
};

static int source_get(const struct source *s, int i, struct img *out)
{
	int n;

	if (s->mem) {
		*out = s->mem[i];
		out->owned = false;
		return 0;
	}
	out->rgb = stbi_load(s->paths[i], &out->w, &out->h, &n, 3);
	out->owned = true;
	if (!out->rgb) {
		fprintf(stderr, "%s: %s\n", s->paths[i], stbi_failure_reason());
		return -1;
	}
	return 0;
}

static void img_release(struct img *im)
{
	if (im->owned)
		free(im->rgb);
	im->rgb = NULL;
}

static const char *base_name(const char *p)
{
	const char *s = strrchr(p, '/');

	return s ? s + 1 : p;
}

/* float: 8-bit values are exact, and at 4032x3024 it saves 100 MB per array over double */
static float *green_of(const struct img *im)
{
	size_t n = (size_t)im->w * im->h;
	float *g = malloc(n * sizeof *g);

	if (!g)
		return NULL;
	for (size_t i = 0; i < n; i++)
		g[i] = im->rgb[3 * i + 1];
	return g;
}

static double centre_mean(const float *g, int w, int h)
{
	double s = 0;
	long n = 0;

	for (int y = h / 4; y < 3 * h / 4; y++)
		for (int x = w / 4; x < 3 * w / 4; x++, n++)
			s += g[(size_t)y * w + x];
	return n ? s / n : 0;
}

/* ---- FFT (radix 2, TILE points) ---- */

static double complex fft_tw[TILE / 2];
static int fft_rev[TILE];
static double hann[TILE];
static double gauss[9];		/* sigma 1, radius 4 (scipy's truncate 4) */

static void dsp_init(void)
{
	double s = 0;

	for (int k = 0; k < TILE / 2; k++)
		fft_tw[k] = cexp(-2.0 * PI * I * k / TILE);
	for (int i = 0; i < TILE; i++) {
		int r = 0;

		for (int b = 0; b < LOG2_TILE; b++)
			if (i >> b & 1)
				r |= 1 << (LOG2_TILE - 1 - b);
		fft_rev[i] = r;
		hann[i] = 0.5 - 0.5 * cos(2.0 * PI * i / (TILE - 1));	/* np.hanning */
	}
	for (int j = -4; j <= 4; j++)
		s += gauss[j + 4] = exp(-0.5 * j * j);
	for (int j = 0; j < 9; j++)
		gauss[j] /= s;
}

static void fft1(double complex *x, bool inverse)
{
	for (int i = 0; i < TILE; i++)
		if (i < fft_rev[i]) {
			double complex t = x[i];

			x[i] = x[fft_rev[i]];
			x[fft_rev[i]] = t;
		}
	for (int len = 2; len <= TILE; len <<= 1) {
		int half = len / 2, step = TILE / len;

		for (int i = 0; i < TILE; i += len)
			for (int j = 0; j < half; j++) {
				double complex w = inverse ? conj(fft_tw[j * step]) : fft_tw[j * step];
				double complex u = x[i + j], v = x[i + j + half] * w;

				x[i + j] = u + v;
				x[i + j + half] = u - v;
			}
	}
}

/* Unnormalized: argmax and ratios only. */
static void fft2(double complex *a, bool inverse, double complex *col)
{
	for (int r = 0; r < TILE; r++)
		fft1(a + r * TILE, inverse);
	for (int c = 0; c < TILE; c++) {
		for (int r = 0; r < TILE; r++)
			col[r] = a[r * TILE + c];
		fft1(col, inverse);
		for (int r = 0; r < TILE; r++)
			a[r * TILE + c] = col[r];
	}
}

/* ---- one tile ---- */

struct scratch {
	double a[TILE * TILE], b[TILE * TILE], t[TILE * TILE];
	double complex z[TILE * TILE], p[TILE * TILE], col[TILE];
	double complex er[TILE * RN], ec[TILE * RN], q[TILE * RN];
};

static int reflect(int i, int n)	/* scipy mode 'reflect': d c b a | a b c d | d c b a */
{
	return i < 0 ? -i - 1 : i >= n ? 2 * n - i - 1 : i;
}

/* mean(gx^2 + gy^2) of np.gradient(gaussian_filter(a, 1.0)) */
static double sharpness(const double *a, double *t, double *g)
{
	double s = 0;

	for (int r = 0; r < TILE; r++)
		for (int c = 0; c < TILE; c++) {
			double v = 0;

			for (int j = -4; j <= 4; j++)
				v += gauss[j + 4] * a[r * TILE + reflect(c + j, TILE)];
			t[r * TILE + c] = v;
		}
	for (int r = 0; r < TILE; r++)
		for (int c = 0; c < TILE; c++) {
			double v = 0;

			for (int j = -4; j <= 4; j++)
				v += gauss[j + 4] * t[reflect(r + j, TILE) * TILE + c];
			g[r * TILE + c] = v;
		}
	for (int r = 0; r < TILE; r++)
		for (int c = 0; c < TILE; c++) {
			double gy = r == 0 ? g[TILE + c] - g[c]
				    : r == TILE - 1 ? g[r * TILE + c] - g[(r - 1) * TILE + c]
						    : (g[(r + 1) * TILE + c] - g[(r - 1) * TILE + c]) / 2;
			double gx = c == 0 ? g[r * TILE + 1] - g[r * TILE]
				    : c == TILE - 1 ? g[r * TILE + c] - g[r * TILE + c - 1]
						    : (g[r * TILE + c + 1] - g[r * TILE + c - 1]) / 2;

			s += gx * gx + gy * gy;
		}
	return s / (TILE * TILE);
}

static double fftfreq(int n)
{
	return (n < TILE / 2 ? n : n - TILE) / (double)TILE;
}

/* |sum_k P[k] e^{2 pi i (f_r sr + f_c sc)}| on sr = r0 + (i - RK) st, sc = c0 + (j - RK) st: the
   inverse DFT at fractional shifts, as skimage's upsampled DFT; the best point within lo..hi (both
   axes, offsets from the integer peak ir, ic) into *br, *bc. */
static void corr_grid(struct scratch *s, double r0, double c0, double st, int ir, int ic, double lo, double hi,
		      double *br, double *bc)
{
	double best = -1;
	int bi = RK, bj = RK;

	for (int n = 0; n < TILE; n++) {
		double f = fftfreq(n);
		double complex wc = cexp(2.0 * PI * I * f * (c0 - RK * st)), dc = cexp(2.0 * PI * I * f * st);
		double complex wr = cexp(2.0 * PI * I * f * (r0 - RK * st));

		for (int j = 0; j < RN; j++) {
			s->ec[n * RN + j] = wc;
			s->er[n * RN + j] = wr;
			wc *= dc;
			wr *= dc;
		}
	}
	for (int m = 0; m < TILE; m++) {
		double complex *q = s->q + m * RN;

		for (int j = 0; j < RN; j++)
			q[j] = 0;
		for (int n = 0; n < TILE; n++) {
			double complex pv = s->p[m * TILE + n];
			const double complex *e = s->ec + n * RN;

			for (int j = 0; j < RN; j++)
				q[j] += pv * e[j];
		}
	}
	for (int i = 0; i < RN; i++)
		for (int j = 0; j < RN; j++) {
			double complex v = 0;
			double dr = r0 + (i - RK) * st - ir, dc = c0 + (j - RK) * st - ic, m2;

			if (dr < lo - 1e-9 || dr > hi + 1e-9 || dc < lo - 1e-9 || dc > hi + 1e-9)
				continue;
			for (int m = 0; m < TILE; m++)
				v += s->er[m * RN + i] * s->q[m * RN + j];
			m2 = creal(v) * creal(v) + cimag(v) * cimag(v);
			if (m2 > best) {
				best = m2;
				bi = i;
				bj = j;
			}
		}
	*br = r0 + (bi - RK) * st;
	*bc = c0 + (bj - RK) * st;
}

/* The shift (sr, sc) that registers b onto a, as skimage's phase_cross_correlation(a, b,
   upsample_factor=100, normalization=None) on the Hann-windowed, mean-free tiles in s->a, s->b. */
static void tile_correlate(struct scratch *s, double *sr, double *sc)
{
	double ma = 0, mb = 0, best = -1, r1, c1;
	int bi = 0, ir, ic;

	for (int k = 0; k < TILE * TILE; k++) {
		ma += s->a[k];
		mb += s->b[k];
	}
	ma /= TILE * TILE;
	mb /= TILE * TILE;
	for (int r = 0; r < TILE; r++)
		for (int c = 0; c < TILE; c++) {
			int k = r * TILE + c;
			double w = hann[r] * hann[c];

			s->z[k] = (s->a[k] - ma) * w + I * ((s->b[k] - mb) * w);
		}
	fft2(s->z, false, s->col);
	/* A = FFT(a), B = FFT(b) from Z = FFT(a + i b); P = A conj(B) */
	for (int r = 0; r < TILE; r++)
		for (int c = 0; c < TILE; c++) {
			double complex zk = s->z[r * TILE + c];
			double complex zm = conj(s->z[((TILE - r) % TILE) * TILE + (TILE - c) % TILE]);
			double complex A = (zk + zm) / 2, B = (zk - zm) / (2 * I);

			s->p[r * TILE + c] = A * conj(B);
		}
	memcpy(s->z, s->p, sizeof s->z);
	fft2(s->z, true, s->col);
	for (int k = 0; k < TILE * TILE; k++) {
		double m2 = creal(s->z[k]) * creal(s->z[k]) + cimag(s->z[k]) * cimag(s->z[k]);

		if (m2 > best) {
			best = m2;
			bi = k;
		}
	}
	ir = bi / TILE;
	ic = bi % TILE;
	if (ir > TILE / 2)	/* skimage: shifts > midpoints wrap to negative */
		ir -= TILE;
	if (ic > TILE / 2)
		ic -= TILE;
	/* skimage's upsampled region: 150 points at 0.01 around the integer peak, -0.75 .. +0.74;
	   here a 0.1 grid, then a 0.01 grid around its best, both clipped to that region */
	corr_grid(s, ir, ic, 0.1, ir, ic, -0.75, 0.74, &r1, &c1);
	corr_grid(s, r1, c1, 0.01, ir, ic, -0.75, 0.74, sr, sc);
}

/* ---- registration of one frame ---- */

struct tiles {
	const float *ref, *mov;
	int w, h, px, py, ny, nx;
	double *dx, *dy, *sharp;
	unsigned char *valid;
	atomic_int next;
};

static void *tile_worker(void *arg)
{
	struct tiles *t = arg;
	struct scratch *s = malloc(sizeof *s);
	int total = t->ny * t->nx;

	if (!s)
		return (void *)1;
	for (int k; (k = atomic_fetch_add(&t->next, 1)) < total;) {
		int y = (k / t->nx) * STEP, x = (k % t->nx) * STEP;
		double sr, sc;

		for (int r = 0; r < TILE; r++)
			for (int c = 0; c < TILE; c++)
				s->a[r * TILE + c] = t->ref[(size_t)(y + r) * t->w + x + c];
		t->sharp[k] = sharpness(s->a, s->t, s->b);
		t->valid[k] = 0;
		if (t->sharp[k] < SHARP_MIN || y + t->py < 0 || y + t->py + TILE > t->h || x + t->px < 0 ||
		    x + t->px + TILE > t->w)
			continue;
		for (int r = 0; r < TILE; r++)
			for (int c = 0; c < TILE; c++)
				s->b[r * TILE + c] = t->mov[(size_t)(y + t->py + r) * t->w + x + t->px + c];
		tile_correlate(s, &sr, &sc);
		t->dx[k] = t->px - sc;
		t->dy[k] = t->py - sr;
		t->valid[k] = 1;
	}
	free(s);
	return NULL;
}

static int cmp_double(const void *a, const void *b)
{
	double x = *(const double *)a, y = *(const double *)b;

	return x < y ? -1 : x > y;
}

static double median(double *v, int n)	/* numpy: the mean of the two middle values when even */
{
	qsort(v, (size_t)n, sizeof *v, cmp_double);
	return n % 2 ? v[n / 2] : (v[n / 2 - 1] + v[n / 2]) / 2;
}

struct cand {
	double dx, dy, sharp;
};

static int cmp_sharp_desc(const void *a, const void *b)
{
	double x = ((const struct cand *)a)->sharp, y = ((const struct cand *)b)->sharp;

	return x > y ? -1 : x < y;
}

/* Component-wise median of the candidates within r of (cx, cy) (all when r < 0); their count. */
static int median_near(const struct cand *c, int n, double cx, double cy, double r, double *ox, double *oy,
		       double *tmp)
{
	int m = 0;

	for (int i = 0; i < n; i++)
		if (r < 0 || hypot(c[i].dx - cx, c[i].dy - cy) <= r)
			tmp[m++] = c[i].dx;
	if (m == 0)
		return 0;
	*ox = median(tmp, m);
	m = 0;
	for (int i = 0; i < n; i++)
		if (r < 0 || hypot(c[i].dx - cx, c[i].dy - cy) <= r)
			tmp[m++] = c[i].dy;
	*oy = median(tmp, m);
	return m;
}

/* pxmerge.py's dominant(): the dominant cluster of tile shifts near the prior. -1 if fewer than 4
   tiles are candidates. */
static int dominant(const struct tiles *t, double prx, double pry, double search, double *ox, double *oy,
		    int *nnear, int *ncand)
{
	int total = t->ny * t->nx, n = 0, nn = 0, keep;
	struct cand *c = malloc((size_t)total * sizeof *c), *near;
	double *tmp = malloc((size_t)total * sizeof *tmp), cx, cy;
	static const double radii[3] = { 1.0, 0.5, 0.3 };

	if (!c || !tmp) {
		free(c);
		free(tmp);
		return -1;
	}
	for (int k = 0; k < total; k++) {
		if (!t->valid[k] || fabs(t->dx[k] - prx) > search || fabs(t->dy[k] - pry) > search)
			continue;
		if (hypot(prx, pry) > 2.0 && hypot(t->dx[k], t->dy[k]) <= 1.0)
			continue;	/* a far prediction: about 0 is the fixed-pattern lock */
		c[n].dx = t->dx[k];
		c[n].dy = t->dy[k];
		c[n].sharp = t->sharp[k];
		n++;
	}
	*ncand = n;
	if (n < 4) {
		free(c);
		free(tmp);
		return -1;
	}
	median_near(c, n, 0, 0, -1, &cx, &cy, tmp);
	for (int i = 0; i < 3; i++) {
		double nx, ny;

		if (median_near(c, n, cx, cy, radii[i], &nx, &ny, tmp) >= 4) {
			cx = nx;
			cy = ny;
		}
	}
	near = malloc((size_t)n * sizeof *near);
	if (!near) {
		free(c);
		free(tmp);
		return -1;
	}
	for (int i = 0; i < n; i++)
		if (hypot(c[i].dx - cx, c[i].dy - cy) <= 0.3)
			near[nn++] = c[i];
	*nnear = nn;
	if (nn > 0) {	/* the Python's median of none would be NaN: keep the centre */
		qsort(near, (size_t)nn, sizeof *near, cmp_sharp_desc);
		keep = nn / 4 > 4 ? nn / 4 : 4;
		if (keep > nn)
			keep = nn;
		median_near(near, keep, 0, 0, -1, &cx, &cy, tmp);
	}
	*ox = cx;
	*oy = cy;
	free(near);
	free(c);
	free(tmp);
	return 0;
}

static int register_frame(const float *ref, const float *mov, int w, int h, double prx, double pry,
			  double search, int threads, double *dx, double *dy, int *nnear, int *ncand)
{
	struct tiles t = { .ref = ref, .mov = mov, .w = w, .h = h };
	pthread_t tid[MAX_THREADS];
	int started = 0, r;

	t.px = (int)nearbyint(prx);	/* Python round(): half to even, the default rounding mode */
	t.py = (int)nearbyint(pry);
	t.ny = h >= TILE ? (h - TILE) / STEP + 1 : 0;
	t.nx = w >= TILE ? (w - TILE) / STEP + 1 : 0;
	t.dx = calloc((size_t)t.ny * t.nx + 1, sizeof(double));
	t.dy = calloc((size_t)t.ny * t.nx + 1, sizeof(double));
	t.sharp = calloc((size_t)t.ny * t.nx + 1, sizeof(double));
	t.valid = calloc((size_t)t.ny * t.nx + 1, 1);
	atomic_init(&t.next, 0);
	if (!t.dx || !t.dy || !t.sharp || !t.valid) {
		r = -2;
		goto out;
	}
	for (int i = 0; i < threads; i++)
		if (pthread_create(&tid[i], NULL, tile_worker, &t) == 0)
			started++;
	if (!started)
		tile_worker(&t);
	for (int i = 0; i < started; i++)
		pthread_join(tid[i], NULL);
	r = dominant(&t, prx, pry, search, dx, dy, nnear, ncand);
out:
	free(t.dx);
	free(t.dy);
	free(t.sharp);
	free(t.valid);
	return r;
}

/* ---- merge ---- */

struct merge {
	int w, h, ow, oh;
	int s;			/* scale: output (X, Y) samples frame 1 at (X / s, Y / s) */
	bool drizzle;		/* footprint splat (s >= 3 or --pixfrac), else the 2x bilinear one */
	double pixfrac;		/* drizzle footprint side, in input pixels */
	float *acc;		/* oh * ow * 3 */
	float *wsum;		/* oh * ow */
	unsigned char *first;	/* frame 1, RGB */
	float *ref;		/* frame 1, green */
	int quarters[2][2];
	double *dx, *dy;	/* per frame */
};

static void merge_free(struct merge *m)
{
	free(m->acc);
	free(m->wsum);
	free(m->first);
	free(m->ref);
	free(m->dx);
	free(m->dy);
	memset(m, 0, sizeof *m);
}

/* Input indices [*u0, *u1) whose output index 2u + c lies in 0..n_out-1. */
static void strided(int n_in, int n_out, int c, int *u0, int *u1)
{
	int a = (int)ceil(-c / 2.0), b = (int)floor((n_out - 1 - c) / 2.0) + 1;

	*u0 = a > 0 ? a : 0;
	*u1 = b < n_in ? b : n_in;
}

/* Adds img, whose content is shifted by (dx, dy) against frame 1, onto the 2x grid: input pixel u
   lands at output X = 2u + fx, fx = -2 dx, with bilinear weights. */
static void splat(struct merge *m, const unsigned char *rgb, double dx, double dy, double gain)
{
	double fx = -2.0 * dx, fy = -2.0 * dy;
	int ix = (int)floor(fx), iy = (int)floor(fy);
	double ax = fx - ix, ay = fy - iy;

	for (int oy = 0; oy < 2; oy++) {
		double wy = oy ? ay : 1.0 - ay;
		int cy = iy + oy, v0, v1;

		strided(m->h, m->oh, cy, &v0, &v1);
		for (int ox = 0; ox < 2; ox++) {
			double wx = ox ? ax : 1.0 - ax;
			float wgt = (float)(wy * wx), wg = (float)(wy * wx * gain);
			int cx = ix + ox, u0, u1;

			if (wy * wx < 1e-6)
				continue;
			strided(m->w, m->ow, cx, &u0, &u1);
			for (int v = v0; v < v1; v++) {
				size_t orow = (size_t)(2 * v + cy) * m->ow;
				const unsigned char *in = rgb + (size_t)v * m->w * 3;

				for (int u = u0; u < u1; u++) {
					size_t o = orow + 2 * u + cx;
					float *a = m->acc + 3 * o;

					a[0] += wg * in[3 * u];
					a[1] += wg * in[3 * u + 1];
					a[2] += wg * in[3 * u + 2];
					m->wsum[o] += wgt;
				}
			}
		}
	}
}

/* The 1-D drizzle weights of one input pixel landing at f (output units, relative to s * u): the
   overlap of each cell [j - 0.5, j + 0.5] with the footprint [f - len/2, f + len/2]; the first
   cell into *j0, the count returned (at most MAX_SCALE + 2). The same for every pixel of a frame:
   its shift is constant and s * u is a whole cell. */
static int drizzle_kernel(double f, double len, int *j0, float *k)
{
	int a = (int)floor(f - len / 2 - 0.5), b = (int)ceil(f + len / 2 + 0.5), n = 0;

	*j0 = 0;
	for (int j = a; j <= b; j++) {
		double lo = fmax(j - 0.5, f - len / 2), hi = fmin(j + 0.5, f + len / 2);

		if (hi - lo > 1e-9) {
			if (n == 0)
				*j0 = j;
			k[n++] = (float)(hi - lo);
		} else if (n > 0) {
			break;
		}
	}
	return n;
}

struct drizzle_job {
	struct merge *m;
	const unsigned char *rgb;
	float kx[MAX_SCALE + 3], ky[MAX_SCALE + 3], gain;
	int nx, ny, jx0, jy0, band, phase;
	atomic_int next;
};

/* Input rows of bands phase, phase + 2, ...: a footprint reaches at most half a pixel's cells past
   its own, so bands two apart never share an output row. */
static void *drizzle_worker(void *arg)
{
	struct drizzle_job *j = arg;
	struct merge *m = j->m;
	int nb = (m->h + j->band - 1) / j->band;

	for (int b; (b = atomic_fetch_add(&j->next, 1) * 2 + j->phase) < nb;)
		for (int v = b * j->band; v < (b + 1) * j->band && v < m->h; v++) {
			const unsigned char *in = j->rgb + (size_t)v * m->w * 3;

			for (int a = 0; a < j->ny; a++) {
				int Y = m->s * v + j->jy0 + a;
				float *arow, *wrow;

				if (Y < 0 || Y >= m->oh)
					continue;
				arow = m->acc + (size_t)Y * m->ow * 3;
				wrow = m->wsum + (size_t)Y * m->ow;
				for (int c = 0; c < j->nx; c++) {
					int off = j->jx0 + c, u0 = (int)ceil(-off / (double)m->s),
					    u1 = (int)floor((m->ow - 1 - off) / (double)m->s) + 1;
					float wgt = j->ky[a] * j->kx[c], wg = wgt * j->gain;

					u0 = u0 < 0 ? 0 : u0;
					u1 = u1 > m->w ? m->w : u1;
					for (int u = u0; u < u1; u++) {
						size_t X = (size_t)m->s * u + off;
						float *p = arow + 3 * X;

						p[0] += wg * in[3 * u];
						p[1] += wg * in[3 * u + 1];
						p[2] += wg * in[3 * u + 2];
						wrow[X] += wgt;
					}
				}
			}
		}
	return NULL;
}

/* Drizzle: input pixel u of a frame whose content is shifted by (dx, dy) lands at output
   X = s (u - dx); it is a square of side pixfrac * s output pixels, its weight on a cell the overlap
   area (1 for a cell inside it). Bands of input rows in parallel, even bands then odd ones. */
static void drizzle_splat(struct merge *m, const unsigned char *rgb, double dx, double dy, double gain, int threads)
{
	struct drizzle_job j = { .m = m, .rgb = rgb, .gain = (float)gain, .band = 32 };
	double len = m->pixfrac * m->s;
	pthread_t tid[MAX_THREADS];

	j.nx = drizzle_kernel(-m->s * dx, len, &j.jx0, j.kx);
	j.ny = drizzle_kernel(-m->s * dy, len, &j.jy0, j.ky);
	for (j.phase = 0; j.phase < 2; j.phase++) {
		int started = 0;

		atomic_init(&j.next, 0);
		for (int i = 0; i < threads; i++)
			if (pthread_create(&tid[i], NULL, drizzle_worker, &j) == 0)
				started++;
		if (!started)
			drizzle_worker(&j);
		for (int i = 0; i < started; i++)
			pthread_join(tid[i], NULL);
	}
}

/* frame 1 at 2x on the merge grid, output (X, Y) sampling it at (X/2, Y/2): Catmull-Rom, so even
   indices are the pixels and odd ones (-1, 9, 9, -1) / 16 of their neighbours (edges clamped). The
   Python uses scipy's cubic B-spline here. */
static float *bicubic2x(const unsigned char *rgb, int w, int h)
{
	int ow = 2 * w, oh = 2 * h;
	float *t = malloc((size_t)h * ow * 3 * sizeof *t), *o = malloc((size_t)oh * ow * 3 * sizeof *o);

	if (!t || !o) {
		free(t);
		free(o);
		return NULL;
	}
	for (int y = 0; y < h; y++)
		for (int X = 0; X < ow; X++)
			for (int c = 0; c < 3; c++) {
				const unsigned char *r = rgb + (size_t)y * w * 3 + c;
				int k = X / 2;
				float v;

				if (X % 2 == 0) {
					v = r[3 * k];
				} else {
					int k0 = k > 0 ? k - 1 : 0, k2 = k + 1 < w ? k + 1 : w - 1,
					    k3 = k + 2 < w ? k + 2 : w - 1;

					v = (-r[3 * k0] + 9.0f * r[3 * k] + 9.0f * r[3 * k2] - r[3 * k3]) / 16.0f;
				}
				t[((size_t)y * ow + X) * 3 + c] = v;
			}
	for (int Y = 0; Y < oh; Y++)
		for (int X = 0; X < ow; X++)
			for (int c = 0; c < 3; c++) {
				int k = Y / 2;
				float v;

				if (Y % 2 == 0) {
					v = t[((size_t)k * ow + X) * 3 + c];
				} else {
					int k0 = k > 0 ? k - 1 : 0, k2 = k + 1 < h ? k + 1 : h - 1,
					    k3 = k + 2 < h ? k + 2 : h - 1;

					v = (-t[((size_t)k0 * ow + X) * 3 + c] + 9.0f * t[((size_t)k * ow + X) * 3 + c] +
					     9.0f * t[((size_t)k2 * ow + X) * 3 + c] - t[((size_t)k3 * ow + X) * 3 + c]) /
					    16.0f;
				}
				o[((size_t)Y * ow + X) * 3 + c] = v;
			}
	free(t);
	return o;
}

static double phase_of(double d)	/* Python's (-d) % 1 */
{
	double p = fmod(-d, 1.0);

	return p < 0 ? p + 1.0 : p;
}

static const char *py_float(double v, char *buf, size_t n)	/* Python's str() of a float, roughly */
{
	snprintf(buf, n, "%.12g", v);
	if (!strpbrk(buf, ".eni"))
		strncat(buf, ".0", n - strlen(buf) - 1);
	return buf;
}

/* Registers and splats every frame of src. 0, or 1 (no shift found), 2 (bad input), 3 (memory). */
static int merge_run(const struct source *src, const int (*steps)[2], double search, int threads, bool verbose,
		     int scale, double pixfrac, struct merge *m)
{
	struct img first, f;
	double ref_mean, carry_x = 0, carry_y = 0;

	memset(m, 0, sizeof *m);
	if (source_get(src, 0, &first))
		return 2;
	m->w = first.w;
	m->h = first.h;
	m->s = scale;
	m->drizzle = scale >= 3 || pixfrac > 0;
	m->pixfrac = pixfrac > 0 ? pixfrac : DEFAULT_PIXFRAC;
	m->ow = scale * m->w;
	m->oh = scale * m->h;
	m->first = malloc((size_t)m->w * m->h * 3);
	m->ref = green_of(&first);
	m->acc = calloc((size_t)m->ow * m->oh * 3, sizeof(float));
	m->wsum = calloc((size_t)m->ow * m->oh, sizeof(float));
	m->dx = calloc((size_t)src->n, sizeof(double));
	m->dy = calloc((size_t)src->n, sizeof(double));
	if (!m->first || !m->ref || !m->acc || !m->wsum || !m->dx || !m->dy) {
		img_release(&first);
		return 3;
	}
	memcpy(m->first, first.rgb, (size_t)m->w * m->h * 3);
	img_release(&first);
	ref_mean = centre_mean(m->ref, m->w, m->h);
	if (verbose) {
		printf("%d frames %dx%d\n", src->n, m->w, m->h);
		if (m->drizzle)
			printf("  output %dx%d: %dx, drizzle pixfrac %.2f\n", m->ow, m->oh, m->s, m->pixfrac);
	}
	for (int i = 0; i < src->n; i++) {
		double pred_x = -steps[i][0] * px_per_step[0], pred_y = -steps[i][1] * px_per_step[1];
		const char *name = src->paths ? base_name(src->paths[i]) : "frame";
		float *g;
		double gain, dx = 0, dy = 0;
		int nn = 0, nc = 0;

		if (i == 0) {
			f.w = m->w;
			f.h = m->h;
			f.rgb = m->first;
			f.owned = false;
			g = m->ref;
			if (verbose)
				printf("  %s: reference\n", name);
		} else {
			double prx = pred_x + carry_x, pry = pred_y + carry_y;

			if (source_get(src, i, &f))
				return 2;
			if (f.w != m->w || f.h != m->h) {
				fprintf(stderr, "  %s: %dx%d, not the first frame's size\n", name, f.w, f.h);
				img_release(&f);
				return 2;
			}
			g = green_of(&f);
			if (!g) {
				img_release(&f);
				return 3;
			}
			int r = register_frame(m->ref, g, m->w, m->h, prx, pry, search, threads, &dx, &dy, &nn, &nc);
			if (r) {
				char b[32];

				if (r == -2) {
					free(g);
					img_release(&f);
					return 3;
				}
				fprintf(stderr,
					"  %s: no shift found within %s px of the predicted (%+.2f, %+.2f): not this "
					"capture's frame, or nothing sharp\n",
					name, py_float(search, b, sizeof b), prx, pry);
				free(g);
				img_release(&f);
				return 1;
			}
			carry_x = dx - pred_x;
			carry_y = dy - pred_y;
			if (verbose)
				printf("  %s: shift %+.3f, %+.3f px (plan %+.2f, %+.2f; %d of %d tiles agree); "
				       "sub-pixel phase %.2f, %.2f\n",
				       name, dx, dy, pred_x, pred_y, nn, nc, phase_of(dx), phase_of(dy));
		}
		m->dx[i] = dx;
		m->dy[i] = dy;
		m->quarters[(int)nearbyint(2 * phase_of(dy)) % 2][(int)nearbyint(2 * phase_of(dx)) % 2]++;
		gain = ref_mean / fmax(centre_mean(g, m->w, m->h), 1e-3);
		if (m->drizzle)
			drizzle_splat(m, f.rgb, dx, dy, gain, threads);
		else
			splat(m, f.rgb, dx, dy, gain);
		if (i > 0) {
			free(g);
			img_release(&f);
		}
	}
	if (verbose)
		printf("  frames per 2x grid position (x 0 / 0.5, y 0 / 0.5): [%d %d] [%d %d]\n", m->quarters[0][0],
		       m->quarters[0][1], m->quarters[1][0], m->quarters[1][1]);
	return 0;
}

/* (acc + k cubic) / (wsum + k), in place into acc */
static void merge_finish(struct merge *m, const float *cubic)
{
	size_t n = (size_t)m->ow * m->oh;

	for (size_t i = 0; i < n; i++)
		for (int c = 0; c < 3; c++)
			m->acc[3 * i + c] = (m->acc[3 * i + c] + FILL_K * cubic[3 * i + c]) / (m->wsum[i] + FILL_K);
}

/* ---- output ---- */

static unsigned char *to_u8(const float *v, size_t n)	/* clip(v + 0.5), truncated */
{
	unsigned char *o = malloc(n);

	if (!o)
		return NULL;
	for (size_t i = 0; i < n; i++) {
		float x = v[i] + 0.5f;

		o[i] = x <= 0 ? 0 : x >= 255 ? 255 : (unsigned char)x;
	}
	return o;
}

static bool ends_with(const char *s, const char *suf)
{
	size_t a = strlen(s), b = strlen(suf);

	return a >= b && strcasecmp(s + a - b, suf) == 0;
}

static int write_image(const char *path, int w, int h, const unsigned char *rgb)
{
	if (ends_with(path, ".ppm")) {
		FILE *fp = fopen(path, "wb");
		int ok;

		if (!fp)
			return -1;
		fprintf(fp, "P6\n%d %d\n255\n", w, h);
		ok = fwrite(rgb, 3, (size_t)w * h, fp) == (size_t)w * h;
		return fclose(fp) == 0 && ok ? 0 : -1;
	}
	return stbi_write_png(path, w, h, 3, rgb, w * 3) ? 0 : -1;
}

static int write_float(const char *path, int w, int h, const float *v)
{
	unsigned char *u = to_u8(v, (size_t)w * h * 3);
	int r;

	if (!u)
		return -1;
	r = write_image(path, w, h, u);
	free(u);
	return r;
}

/* The integral-image sum of e over rows [r0, r1] x cols [c0, c1] (inclusive). */
static double box(const double *ii, int w, int r0, int r1, int c0, int c1)
{
	int W = w + 1;

	return ii[(size_t)(r1 + 1) * W + c1 + 1] - ii[(size_t)r0 * W + c1 + 1] - ii[(size_t)(r1 + 1) * W + c0] +
	       ii[(size_t)r0 * W + c0];
}

/* [a, b] split into in-range segments under scipy's 'reflect' (at most 3, window shorter than n) */
static int segments(int a, int b, int n, int seg[3][2])
{
	int k = 0;

	if (a < 0) {
		seg[k][0] = 0;
		seg[k][1] = -a - 1;
		k++;
	}
	seg[k][0] = a < 0 ? 0 : a;
	seg[k][1] = b >= n ? n - 1 : b;
	k++;
	if (b >= n) {
		seg[k][0] = 2 * n - 1 - b;
		seg[k][1] = n - 1;
		k++;
	}
	return k;
}

/* pxmerge.py's sharpest_square(ref, 512): gradient energy, a 128 px box (scipy uniform_filter,
   'reflect') sampled every 64 px, the first maximum; the square's top-left corner. */
static void sharpest_square(const float *g, int w, int h, int *x0, int *y0)
{
	const int size = 512, box_n = size / 4, pitch = size / 8;
	double *ii = calloc((size_t)(w + 1) * (h + 1), sizeof *ii), best = -1;
	int by = 0, bx = 0;

	if (!ii) {
		*x0 = *y0 = 0;
		return;
	}
	for (int y = 0; y < h; y++) {
		double row = 0;

		for (int x = 0; x < w; x++) {
			size_t k = (size_t)y * w + x;
			double gy = h < 2 ? 0 : y == 0 ? g[k + w] - g[k] : y == h - 1 ? g[k] - g[k - w] : (g[k + w] - g[k - w]) / 2;
			double gx = w < 2 ? 0 : x == 0 ? g[k + 1] - g[k] : x == w - 1 ? g[k] - g[k - 1] : (g[k + 1] - g[k - 1]) / 2;

			row += gx * gx + gy * gy;
			ii[(size_t)(y + 1) * (w + 1) + x + 1] = ii[(size_t)y * (w + 1) + x + 1] + row;
		}
	}
	for (int y = 0; y < h; y += pitch)
		for (int x = 0; x < w; x += pitch) {
			int rs[3][2], cs[3][2], nr, nc;
			double s = 0;

			/* an even box of 128 at i covers i - 64 .. i + 63 (scipy's origin 0) */
			nr = segments(y - box_n / 2, y + box_n / 2 - 1, h, rs);
			nc = segments(x - box_n / 2, x + box_n / 2 - 1, w, cs);
			for (int a = 0; a < nr; a++)
				for (int b = 0; b < nc; b++)
					if (rs[a][0] <= rs[a][1] && cs[b][0] <= cs[b][1])
						s += box(ii, w, rs[a][0], rs[a][1], cs[b][0], cs[b][1]);
			if (s > best) {
				best = s;
				by = y;
				bx = x;
			}
		}
	free(ii);
	by = by < size / 2 ? size / 2 : by;
	by = by > h - size / 2 ? h - size / 2 : by;
	bx = bx < size / 2 ? size / 2 : bx;
	bx = bx > w - size / 2 ? w - size / 2 : bx;
	*x0 = bx - size / 2 < 0 ? 0 : bx - size / 2;
	*y0 = by - size / 2 < 0 ? 0 : by - size / 2;
}

static int write_outputs(const char *out, const struct merge *m, const float *merged, const float *cubic)
{
	const char *dot = strrchr(base_name(out), '.');
	size_t stem_len = dot ? (size_t)(dot - out) : strlen(out);
	const char *ext = dot ? dot : ".png";
	char *pb = malloc(stem_len + 32), *pc = malloc(stem_len + 32);
	int x0, y0, cw, ch, r = 0;
	unsigned char *crop;

	if (!pb || !pc) {
		free(pb);
		free(pc);
		return -1;
	}
	snprintf(pb, stem_len + 32, "%.*s-bicubic%s", (int)stem_len, out, ext);
	snprintf(pc, stem_len + 32, "%.*s-crop%s", (int)stem_len, out, ext);
	r |= write_float(out, m->ow, m->oh, merged);
	r |= write_float(pb, m->ow, m->oh, cubic);
	sharpest_square(m->ref, m->w, m->h, &x0, &y0);
	cw = m->ow - 2 * x0 < 1024 ? m->ow - 2 * x0 : 1024;
	ch = m->oh - 2 * y0 < 1024 ? m->oh - 2 * y0 : 1024;
	crop = malloc((size_t)2 * cw * ch * 3);
	if (crop) {
		for (int y = 0; y < ch; y++)
			for (int x = 0; x < 2 * cw; x++) {
				const float *src = x < cw ? merged : cubic;
				size_t o = ((size_t)(2 * y0 + y) * m->ow + 2 * x0 + (x < cw ? x : x - cw)) * 3;

				for (int c = 0; c < 3; c++) {
					float v = src[o + c] + 0.5f;

					crop[((size_t)y * 2 * cw + x) * 3 + c] = v <= 0 ? 0 : v >= 255 ? 255 : (unsigned char)v;
				}
			}
		r |= write_image(pc, 2 * cw, ch, crop);
		free(crop);
	} else {
		r = -1;
	}
	if (!r)
		printf("wrote %s, %s, %s (frame 1 at x %d..%d, y %d..%d: merged left, bicubic right)\n", out,
		       base_name(pb), base_name(pc), x0, x0 + 512, y0, y0 + 512);
	else
		fprintf(stderr, "writing %s or its companions failed\n", out);
	free(pb);
	free(pc);
	return r;
}

/* ---- drizzle output (any scale), streamed by rows ---- */

static void cr_weights(double t, float w[4])	/* Catmull-Rom at t in [0, 1) between taps 1 and 2 */
{
	w[0] = (float)((-t * t * t + 2 * t * t - t) / 2);
	w[1] = (float)((3 * t * t * t - 5 * t * t + 2) / 2);
	w[2] = (float)((-3 * t * t * t + 4 * t * t + t) / 2);
	w[3] = (float)((t * t * t - t * t) / 2);
}

static int clampi(int v, int lo, int hi)
{
	return v < lo ? lo : v > hi ? hi : v;
}

/* Frame 1's Catmull-Rom at (X / s, Y / s), one output row at a time; the horizontally interpolated
   input rows are kept for the 4 taps (a row is used by s output rows in a row). */
struct bicrow {
	const unsigned char *rgb;
	int w, h, s, tag[4];
	float wt[MAX_SCALE][4];	/* per phase X % s */
	float *hrow[4], *row;	/* s * w * 3 each */
};

static int bicrow_init(struct bicrow *b, const unsigned char *rgb, int w, int h, int s)
{
	memset(b, 0, sizeof *b);
	b->rgb = rgb;
	b->w = w;
	b->h = h;
	b->s = s;
	for (int p = 0; p < s; p++)
		cr_weights((double)p / s, b->wt[p]);
	for (int i = 0; i < 4; i++) {
		b->tag[i] = -1;
		b->hrow[i] = malloc((size_t)s * w * 3 * sizeof(float));
		if (!b->hrow[i])
			return -1;
	}
	b->row = malloc((size_t)s * w * 3 * sizeof(float));
	return b->row ? 0 : -1;
}

static void bicrow_free(struct bicrow *b)
{
	for (int i = 0; i < 4; i++)
		free(b->hrow[i]);
	free(b->row);
}

static const float *bicrow_h(struct bicrow *b, int r)	/* input row r (clamped) at s x in width */
{
	int slot = (r = clampi(r, 0, b->h - 1)) & 3;
	const unsigned char *in = b->rgb + (size_t)r * b->w * 3;
	float *o = b->hrow[slot];

	if (b->tag[slot] == r)
		return o;
	for (int X = 0; X < b->s * b->w; X++) {
		int k = X / b->s;
		const float *wt = b->wt[X % b->s];
		const unsigned char *p0 = in + 3 * clampi(k - 1, 0, b->w - 1), *p1 = in + 3 * k,
				    *p2 = in + 3 * clampi(k + 1, 0, b->w - 1), *p3 = in + 3 * clampi(k + 2, 0, b->w - 1);

		for (int c = 0; c < 3; c++)
			o[3 * X + c] = wt[0] * p0[c] + wt[1] * p1[c] + wt[2] * p2[c] + wt[3] * p3[c];
	}
	b->tag[slot] = r;
	return o;
}

static const float *bicrow_get(struct bicrow *b, int Y)
{
	int k = Y / b->s;
	const float *wt = b->wt[Y % b->s];
	const float *r0 = bicrow_h(b, k - 1), *r1 = bicrow_h(b, k), *r2 = bicrow_h(b, k + 1), *r3 = bicrow_h(b, k + 2);

	for (size_t i = 0; i < (size_t)b->s * b->w * 3; i++)
		b->row[i] = wt[0] * r0[i] + wt[1] * r1[i] + wt[2] * r2[i] + wt[3] * r3[i];
	return b->row;
}

/* Frame 1's Catmull-Rom at (x, y), one channel (selftest) */
static float catmull_at(const unsigned char *rgb, int w, int h, double x, double y, int c)
{
	int kx = (int)floor(x), ky = (int)floor(y);
	float wx[4], wy[4], v = 0;

	cr_weights(x - kx, wx);
	cr_weights(y - ky, wy);
	for (int i = 0; i < 4; i++)
		for (int j = 0; j < 4; j++)
			v += wy[i] * wx[j] *
			     rgb[((size_t)clampi(ky - 1 + i, 0, h - 1) * w + clampi(kx - 1 + j, 0, w - 1)) * 3 + c];
	return v;
}

/* A PNG (zlib level 1, filter Sub) or binary PPM written row by row. */
struct rowout {
	FILE *fp;
	bool ppm;
	int w;
	z_stream z;
	unsigned char *line, *zbuf;
};

#define ZCHUNK (1u << 20)

static void be32(unsigned char *p, uint32_t v)
{
	p[0] = (unsigned char)(v >> 24);
	p[1] = (unsigned char)(v >> 16);
	p[2] = (unsigned char)(v >> 8);
	p[3] = (unsigned char)v;
}

static int png_chunk(FILE *fp, const char *type, const unsigned char *data, uint32_t len)
{
	unsigned char b[8];
	uLong crc = crc32(crc32(0L, Z_NULL, 0), (const Bytef *)type, 4);

	if (len)
		crc = crc32(crc, data, len);
	be32(b, len);
	memcpy(b + 4, type, 4);
	if (fwrite(b, 1, 8, fp) != 8 || (len && fwrite(data, 1, len, fp) != len))
		return -1;
	be32(b, (uint32_t)crc);
	return fwrite(b, 1, 4, fp) == 4 ? 0 : -1;
}

static int rowout_open(struct rowout *o, const char *path, int w, int h)
{
	static const unsigned char sig[8] = { 0x89, 'P', 'N', 'G', '\r', '\n', 0x1A, '\n' };
	unsigned char ihdr[13];

	memset(o, 0, sizeof *o);
	o->w = w;
	o->ppm = ends_with(path, ".ppm");
	o->fp = fopen(path, "wb");
	if (!o->fp)
		return -1;
	if (o->ppm)
		return fprintf(o->fp, "P6\n%d %d\n255\n", w, h) > 0 ? 0 : -1;
	be32(ihdr, (uint32_t)w);
	be32(ihdr + 4, (uint32_t)h);
	ihdr[8] = 8;	/* bit depth */
	ihdr[9] = 2;	/* RGB */
	ihdr[10] = ihdr[11] = ihdr[12] = 0;
	o->line = malloc((size_t)w * 3 + 1);
	o->zbuf = malloc(ZCHUNK);
	if (!o->line || !o->zbuf || fwrite(sig, 1, 8, o->fp) != 8 || png_chunk(o->fp, "IHDR", ihdr, 13) ||
	    deflateInit(&o->z, 1) != Z_OK)
		return -1;
	o->z.next_out = o->zbuf;
	o->z.avail_out = ZCHUNK;
	return 0;
}

static int rowout_deflate(struct rowout *o, int flush)
{
	int r;

	do {
		r = deflate(&o->z, flush);
		if (r == Z_STREAM_ERROR)
			return -1;
		if (o->z.avail_out == 0 || (flush == Z_FINISH && o->z.avail_out < ZCHUNK)) {
			if (png_chunk(o->fp, "IDAT", o->zbuf, ZCHUNK - o->z.avail_out))
				return -1;
			o->z.next_out = o->zbuf;
			o->z.avail_out = ZCHUNK;
		}
	} while (flush == Z_FINISH ? r != Z_STREAM_END : o->z.avail_in > 0);
	return 0;
}

static int rowout_row(struct rowout *o, const unsigned char *rgb)
{
	size_t n = (size_t)o->w * 3;

	if (o->ppm)
		return fwrite(rgb, 1, n, o->fp) == n ? 0 : -1;
	o->line[0] = 1;	/* filter Sub */
	for (size_t i = 0; i < n; i++)
		o->line[1 + i] = (unsigned char)(rgb[i] - (i >= 3 ? rgb[i - 3] : 0));
	o->z.next_in = o->line;
	o->z.avail_in = (uInt)(n + 1);
	return rowout_deflate(o, Z_NO_FLUSH);
}

static int rowout_close(struct rowout *o)
{
	int r = 0;

	if (!o->fp)
		return -1;
	if (!o->ppm) {
		r |= rowout_deflate(o, Z_FINISH);
		r |= png_chunk(o->fp, "IEND", NULL, 0);
		deflateEnd(&o->z);
	}
	r |= fclose(o->fp) ? -1 : 0;
	free(o->line);
	free(o->zbuf);
	o->fp = NULL;
	return r;
}

static unsigned char u8(float v)	/* clip(v + 0.5), truncated, as to_u8 */
{
	float x = v + 0.5f;

	return x <= 0 ? 0 : x >= 255 ? 255 : (unsigned char)x;
}

/* The drizzle merge's outputs: merged = (acc + k bicubic) / (wsum + k) and the bicubic, row by
   row, and the crop (the sharpest 512 px square of frame 1, at s). */
static int finish_drizzle(const struct merge *m, const char *out)
{
	const char *dot = strrchr(base_name(out), '.');
	size_t stem_len = dot ? (size_t)(dot - out) : strlen(out), n = (size_t)m->ow * m->oh, reached = 0, low = 0;
	const char *ext = dot ? dot : ".png";
	char *pb = malloc(stem_len + 32), *pc = malloc(stem_len + 32);
	struct rowout om, ob, oc;
	struct bicrow br;
	unsigned char *rm = malloc((size_t)m->ow * 3), *rb = malloc((size_t)m->ow * 3), *crop;
	int x0, y0, cw, ch, cy0, cx0, r = 0;

	for (size_t i = 0; i < n; i++) {
		reached += m->wsum[i] > 0.25f;
		low += m->wsum[i] < 0.25f;
	}
	printf("  grid cells reached: %.1f%% with weight > 0.25\n", 100.0 * reached / n);
	printf("  cells with weight < 0.25: %.2f%% (pulled toward the bicubic)\n", 100.0 * low / n);
	sharpest_square(m->ref, m->w, m->h, &x0, &y0);
	cy0 = m->s * y0;
	cx0 = m->s * x0;
	cw = m->ow - cx0 < 512 * m->s ? m->ow - cx0 : 512 * m->s;
	ch = m->oh - cy0 < 512 * m->s ? m->oh - cy0 : 512 * m->s;
	crop = malloc((size_t)2 * cw * ch * 3);
	if (!pb || !pc || !rm || !rb || !crop || bicrow_init(&br, m->first, m->w, m->h, m->s)) {
		r = -1;
		goto out;
	}
	snprintf(pb, stem_len + 32, "%.*s-bicubic%s", (int)stem_len, out, ext);
	snprintf(pc, stem_len + 32, "%.*s-crop%s", (int)stem_len, out, ext);
	r |= rowout_open(&om, out, m->ow, m->oh);
	r |= rowout_open(&ob, pb, m->ow, m->oh);
	for (int Y = 0; !r && Y < m->oh; Y++) {
		const float *bic = bicrow_get(&br, Y), *a = m->acc + (size_t)Y * m->ow * 3;
		const float *ws = m->wsum + (size_t)Y * m->ow;

		for (int X = 0; X < m->ow; X++)
			for (int c = 0; c < 3; c++) {
				size_t i = (size_t)3 * X + c;

				rm[i] = u8((a[i] + FILL_K * bic[i]) / (ws[X] + FILL_K));
				rb[i] = u8(bic[i]);
			}
		r |= rowout_row(&om, rm);
		r |= rowout_row(&ob, rb);
		if (Y >= cy0 && Y < cy0 + ch) {
			unsigned char *cr = crop + (size_t)(Y - cy0) * 2 * cw * 3;

			memcpy(cr, rm + (size_t)cx0 * 3, (size_t)cw * 3);
			memcpy(cr + (size_t)cw * 3, rb + (size_t)cx0 * 3, (size_t)cw * 3);
		}
	}
	r |= rowout_close(&om);
	r |= rowout_close(&ob);
	if (!r) {
		r |= rowout_open(&oc, pc, 2 * cw, ch);
		for (int y = 0; !r && y < ch; y++)
			r |= rowout_row(&oc, crop + (size_t)y * 2 * cw * 3);
		r |= rowout_close(&oc);
	}
	bicrow_free(&br);
out:
	if (!r)
		printf("wrote %s, %s, %s (frame 1 at x %d..%d, y %d..%d: merged left, bicubic right)\n", out,
		       base_name(pb), base_name(pc), x0, x0 + 512, y0, y0 + 512);
	else
		fprintf(stderr, "writing %s or its companions failed\n", out);
	free(pb);
	free(pc);
	free(rm);
	free(rb);
	free(crop);
	return r;
}

/* ---- self test ---- */

static uint32_t lcg_state = 12345u;

static uint32_t lcg(void)
{
	lcg_state = lcg_state * 1664525u + 1013904223u;
	return lcg_state >> 8;
}

static int lcg_range(int lo, int hi)	/* lo..hi inclusive */
{
	return lo + (int)(lcg() % (uint32_t)(hi - lo + 1));
}

/* A truth image: a gradient with many hard-edged rectangles and lines, channels a little apart. */
static float *selftest_truth(int tw, int th)
{
	float *t = malloc((size_t)tw * th * 3 * sizeof *t);

	if (!t)
		return NULL;
	for (int y = 0; y < th; y++)
		for (int x = 0; x < tw; x++) {
			float v = 60.0f + 80.0f * x / tw + 40.0f * y / th;

			t[((size_t)y * tw + x) * 3 + 0] = v;
			t[((size_t)y * tw + x) * 3 + 1] = v;
			t[((size_t)y * tw + x) * 3 + 2] = v;
		}
	for (int k = 0; k < 1500; k++) {
		int thin = k % 3 == 0;
		int rw = thin ? lcg_range(1, 2) : lcg_range(2, 60), rh = thin ? lcg_range(20, 120) : lcg_range(2, 60);
		int x0, y0;
		float g = (float)lcg_range(0, 255);

		if (thin && k % 2) {
			int s = rw;

			rw = rh;
			rh = s;
		}
		x0 = lcg_range(0, tw - 1);
		y0 = lcg_range(0, th - 1);
		for (int y = y0; y < y0 + rh && y < th; y++)
			for (int x = x0; x < x0 + rw && x < tw; x++) {
				float *p = t + ((size_t)y * tw + x) * 3;

				p[0] = g;
				p[1] = 0.85f * g + 20.0f;
				p[2] = 255.0f - 0.7f * g;
			}
	}
	return t;
}

#define ST_PAD 24	/* truth pixels around the frames, for negative offsets */

/* A frame: the truth's 2x2 box means at truth offset (ST_PAD + sx, ST_PAD + sy), rounded to 8 bits;
   its content is shifted by (-sx / 2, -sy / 2) against the frame at offset 0. */
static int selftest_frame(const float *t, int tw, int fw, int fh, int sx, int sy, struct img *out)
{
	out->w = fw;
	out->h = fh;
	out->owned = true;
	out->rgb = malloc((size_t)fw * fh * 3);
	if (!out->rgb)
		return -1;
	for (int v = 0; v < fh; v++)
		for (int u = 0; u < fw; u++)
			for (int c = 0; c < 3; c++) {
				size_t r0 = (size_t)(2 * v + ST_PAD + sy) * tw, r1 = r0 + tw;
				int x = 2 * u + ST_PAD + sx;
				float s = (t[(r0 + x) * 3 + c] + t[(r0 + x + 1) * 3 + c] + t[(r1 + x) * 3 + c] +
					   t[(r1 + x + 1) * 3 + c]) / 4.0f + 0.5f;

				out->rgb[((size_t)v * fw + u) * 3 + c] = s >= 255 ? 255 : s <= 0 ? 0 : (unsigned char)s;
			}
	return 0;
}

/* The frames of a plan at truth offsets off, merged in memory: every shift within max_err of
   -off / 2, and the merge's RMS against the ideal 2x image below 0.75 of the bicubic's. */
static int selftest_plan(const char *name, const float *truth, int tw, int fw, int fh, int n, const int (*steps)[2],
			 const int (*off)[2], double max_err, int threads)
{
	struct img *frames = calloc((size_t)n, sizeof *frames);
	struct source src = { .n = n, .mem = frames };
	struct merge m;
	double err = 0, se_m = 0, se_c = 0;
	long cnt = 0;
	float *cubic;
	int r, pass;

	if (!frames)
		return 1;
	for (int i = 0; i < n; i++)
		if (selftest_frame(truth, tw, fw, fh, off[i][0], off[i][1], &frames[i]))
			return 1;
	r = merge_run(&src, steps, 3.0, threads, false, 2, 0, &m);
	if (r) {
		printf("selftest %s: merge failed (%d)\n", name, r);
		return 1;
	}
	for (int i = 1; i < n; i++) {
		double ex = -off[i][0] / 2.0, ey = -off[i][1] / 2.0;

		err = fmax(err, fmax(fabs(m.dx[i] - ex), fabs(m.dy[i] - ey)));
	}
	cubic = bicubic2x(m.first, m.w, m.h);
	if (!cubic)
		return 1;
	merge_finish(&m, cubic);
	/* the ideal 2x image: output X sits at truth ST_PAD + X + 0.5, so B[Y][X] is the mean of truth
	   rows ST_PAD + Y .. + 1 and columns ST_PAD + X .. + 1 */
	for (int Y = 32; Y < m.oh - 32; Y++)
		for (int X = 32; X < m.ow - 32; X++)
			for (int c = 0; c < 3; c++) {
				size_t r0 = (size_t)(Y + ST_PAD) * tw, r1 = r0 + tw, x = (size_t)X + ST_PAD;
				double b = (truth[(r0 + x) * 3 + c] + truth[(r0 + x + 1) * 3 + c] + truth[(r1 + x) * 3 + c] +
					    truth[(r1 + x + 1) * 3 + c]) / 4.0;
				size_t o = ((size_t)Y * m.ow + X) * 3 + c;
				double dm = m.acc[o] - b, dc = cubic[o] - b;

				se_m += dm * dm;
				se_c += dc * dc;
				cnt++;
			}
	se_m = sqrt(se_m / cnt);
	se_c = sqrt(se_c / cnt);
	pass = err <= max_err && se_m < 0.75 * se_c;
	printf("selftest %s: %d frames, max shift error %.3f px; merged rms %.2f, bicubic rms %.2f (ratio %.2f): %s\n",
	       name, n, err, se_m, se_c, se_m / se_c, pass ? "pass" : "FAIL");
	free(cubic);
	merge_free(&m);
	for (int i = 0; i < n; i++)
		img_release(&frames[i]);
	free(frames);
	return pass ? 0 : 1;
}

static float merged_at(const struct merge *m, int X, int Y, int c)
{
	size_t i = (size_t)Y * m->ow + X;
	float b = catmull_at(m->first, m->w, m->h, (double)X / m->s, (double)Y / m->s, c);

	return (m->acc[3 * i + c] + FILL_K * b) / (m->wsum[i] + FILL_K);
}

/* v at output position (xs, ys) of an s-scale merge, bilinear between cells; merged or bicubic */
static float at_s(const struct merge *m, double xs, double ys, int c, bool merged)
{
	int x0 = (int)floor(xs), y0 = (int)floor(ys);
	double fx = xs - x0, fy = ys - y0;
	float v = 0;

	for (int i = 0; i < 2; i++)
		for (int j = 0; j < 2; j++) {
			double w = (i ? fy : 1 - fy) * (j ? fx : 1 - fx);
			int X = clampi(x0 + j, 0, m->ow - 1), Y = clampi(y0 + i, 0, m->oh - 1);

			if (w > 0)
				v += (float)w * (merged ? merged_at(m, X, Y, c)
							: catmull_at(m->first, m->w, m->h, (double)X / m->s, (double)Y / m->s, c));
		}
	return v;
}

/* grid5 drizzled at scale s (default pixfrac): at the 2x ideal's positions (2x grid X sits at s-grid
   s X / 2; bilinear between cells when that is not whole, for merged and bicubic alike) the merge's
   RMS must stay below 0.6 of the bicubic's (0.41 at 3x, 0.09 at 4x; an output row off gives 1.28
   and 0.97). */
static int selftest_scale(const float *truth, int tw, int fw, int fh, const int (*off)[2], int s, int threads)
{
	struct img frames[16];
	struct source src = { .n = 16, .mem = frames };
	struct merge m;
	double se_m = 0, se_c = 0;
	long cnt = 0;
	int pass;

	for (int i = 0; i < 16; i++)
		if (selftest_frame(truth, tw, fw, fh, off[i][0], off[i][1], &frames[i]))
			return 1;
	if (merge_run(&src, grid5, 3.0, threads, false, s, 0, &m)) {
		printf("selftest grid5 at %dx: merge failed\n", s);
		return 1;
	}
	/* every third 2x position: all parities (the even ones are frame 1's own pixels) */
	for (int Y = 32; Y < 2 * fh - 32; Y += 3)
		for (int X = 32; X < 2 * fw - 32; X += 3)
			for (int c = 0; c < 3; c++) {
				size_t r0 = (size_t)(Y + ST_PAD) * tw, r1 = r0 + tw, x = (size_t)X + ST_PAD;
				double b = (truth[(r0 + x) * 3 + c] + truth[(r0 + x + 1) * 3 + c] + truth[(r1 + x) * 3 + c] +
					    truth[(r1 + x + 1) * 3 + c]) / 4.0;
				double dm = at_s(&m, s * X / 2.0, s * Y / 2.0, c, true) - b;
				double dc = at_s(&m, s * X / 2.0, s * Y / 2.0, c, false) - b;

				se_m += dm * dm;
				se_c += dc * dc;
				cnt++;
			}
	se_m = sqrt(se_m / cnt);
	se_c = sqrt(se_c / cnt);
	pass = se_m < 0.6 * se_c;
	printf("selftest grid5 at %dx (drizzle, pixfrac %.2f): at the 2x ideal's positions merged rms %.2f, bicubic rms "
	       "%.2f (ratio %.2f): %s\n",
	       s, m.pixfrac, se_m, se_c, se_m / se_c, pass ? "pass" : "FAIL");
	merge_free(&m);
	for (int i = 0; i < 16; i++)
		img_release(&frames[i]);
	return pass ? 0 : 1;
}

/* A band-limited image (40 sinusoids below 0.35 cycles/px) shifted by exactly (dx, dy), which the
   frames above cannot do (their shifts are half pixels, on the 0.1 px grid): the registration's
   0.01 px step must find it within 0.02 px. */
static int selftest_subpixel(int threads)
{
	const int w = 1024, h = 768, nk = 40;
	const double dx = 5.63, dy = -6.47;
	double u[40], v[40], ph[40], amp[40], mx, my;
	float *a = malloc((size_t)w * h * sizeof *a), *b = malloc((size_t)w * h * sizeof *b);
	int nn, nc, r, pass;

	if (!a || !b) {
		free(a);
		free(b);
		return 1;
	}
	for (int k = 0; k < nk; k++) {
		double f = 0.02 + 0.33 * (lcg() % 10000) / 10000.0, th = 2 * PI * (lcg() % 10000) / 10000.0;

		u[k] = f * cos(th);
		v[k] = f * sin(th);
		ph[k] = 2 * PI * (lcg() % 10000) / 10000.0;
		amp[k] = 5.0 + (lcg() % 1000) / 100.0;
	}
	for (int y = 0; y < h; y++)
		for (int x = 0; x < w; x++) {
			double sa = 128, sb = 128;

			for (int k = 0; k < nk; k++) {
				sa += amp[k] * cos(2 * PI * (u[k] * x + v[k] * y) + ph[k]);
				sb += amp[k] * cos(2 * PI * (u[k] * (x - dx) + v[k] * (y - dy)) + ph[k]);
			}
			a[(size_t)y * w + x] = (float)sa;
			b[(size_t)y * w + x] = (float)sb;
		}
	r = register_frame(a, b, w, h, 5.5, -6.2, 3.0, threads, &mx, &my, &nn, &nc);
	pass = !r && fabs(mx - dx) <= 0.02 && fabs(my - dy) <= 0.02;
	printf("selftest sub-pixel: shift %+.3f, %+.3f px, expected %+.2f, %+.2f (%d of %d tiles): %s\n", mx, my, dx, dy,
	       nn, nc, pass ? "pass" : "FAIL");
	free(a);
	free(b);
	return pass ? 0 : 1;
}

/* The row writers: a 333 x 211 pattern written as PNG and as PPM row by row, read back by
   stb_image, byte for byte. */
static int selftest_rowout(void)
{
	const int w = 333, h = 211;
	const char *dir = getenv("TMPDIR") && *getenv("TMPDIR") ? getenv("TMPDIR") : "/tmp";
	unsigned char *img = malloc((size_t)w * h * 3);
	int r = 0;

	if (!img)
		return 1;
	for (size_t i = 0; i < (size_t)w * h * 3; i++)
		img[i] = (unsigned char)(lcg() >> 3);
	for (int k = 0; k < 2 && !r; k++) {
		char path[4096];
		struct rowout o;
		int fd, rw, rh, n;
		unsigned char *back;

		snprintf(path, sizeof path, "%s/pxmerge-selftest-XXXXXX", dir);
		fd = mkstemp(path);
		if (fd < 0)
			return 1;
		close(fd);
		strncat(path, k ? ".ppm" : ".png", sizeof path - strlen(path) - 1);
		r |= rowout_open(&o, path, w, h);
		for (int y = 0; !r && y < h; y++)
			r |= rowout_row(&o, img + (size_t)y * w * 3);
		r |= rowout_close(&o);
		back = r ? NULL : stbi_load(path, &rw, &rh, &n, 3);
		r |= !back || rw != w || rh != h || memcmp(back, img, (size_t)w * h * 3);
		stbi_image_free(back);
		remove(path);
		path[strlen(path) - 4] = 0;
		remove(path);
	}
	printf("selftest row writers: PNG and PPM read back %s\n", r ? "differently: FAIL" : "identical: pass");
	free(img);
	return r ? 1 : 0;
}

static int selftest(int threads)
{
	const int fw = 1024, fh = 768, tw = 2 * fw + 2 * ST_PAD, th = 2 * fh + 2 * ST_PAD;
	/* pixel4 at exact half pixels (content shifts -5.5, -6.5); grid5 at its plan's offsets in truth
	   pixels, round(2 x 0.917), round(2 y 0.88) (-9 .. +18 and 0 .. +16) */
	static const int off4[4][2] = { { 0, 0 }, { 11, 0 }, { 11, 13 }, { 0, 13 } };
	int off5[16][2], r = 0;
	float *truth = selftest_truth(tw, th);

	if (!truth)
		return 1;
	for (int i = 0; i < 16; i++) {
		off5[i][0] = (int)nearbyint(2 * grid5[i][0] * px_per_step[0]);
		off5[i][1] = (int)nearbyint(2 * grid5[i][1] * px_per_step[1]);
	}
	r |= selftest_plan("pixel4", truth, tw, fw, fh, 4, plan4, off4, 0.05, threads);
	r |= selftest_plan("grid5", truth, tw, fw, fh, 16, grid5, (const int (*)[2])off5, 0.05, threads);
	r |= selftest_scale(truth, tw, fw, fh, (const int (*)[2])off5, 3, threads);
	r |= selftest_scale(truth, tw, fw, fh, (const int (*)[2])off5, 4, threads);
	free(truth);
	r |= selftest_subpixel(threads);
	r |= selftest_rowout();
	printf("selftest %s\n", r ? "FAILED" : "passed");
	return r ? 1 : 0;
}

/* ---- main ---- */

static void usage(FILE *fp)
{
	fprintf(fp, "usage: pxmerge [-o OUT] [--search PX] [--plan pixel4|grid5|grid3] [--steps \"x,y x,y ...\"]\n"
		    "               [--scale 2..4] [--pixfrac P] [--threads N] SHOT...\n"
		    "       pxmerge --selftest\n"
		    "Merges a pixel-shift capture of the iswatch plugin into one image at twice the size.\n");
}

int main(int argc, char **argv)
{
	const char *out = "pxmerge.png", *steps_arg = NULL, *plan_arg = NULL;
	double search = 3.0, pixfrac = 0;
	int scale = 2;
	long cpus = sysconf(_SC_NPROCESSORS_ONLN);
	int threads = cpus < 1 ? 1 : cpus > MAX_THREADS ? MAX_THREADS : (int)cpus, nshots = 0, (*steps)[2] = NULL, r;
	char **shots = calloc((size_t)argc, sizeof *shots);
	bool self = false;
	struct merge m;
	float *cubic;

	plans_init();
	dsp_init();
	if (!shots)
		return 3;
	for (int i = 1; i < argc; i++) {
		const char *a = argv[i];

		if ((!strcmp(a, "-o") || !strcmp(a, "--out")) && i + 1 < argc) {
			out = argv[++i];
		} else if (!strcmp(a, "--search") && i + 1 < argc) {
			search = atof(argv[++i]);
		} else if (!strcmp(a, "--steps") && i + 1 < argc) {
			steps_arg = argv[++i];
		} else if (!strcmp(a, "--plan") && i + 1 < argc) {
			plan_arg = argv[++i];
		} else if (!strcmp(a, "--scale") && i + 1 < argc) {
			scale = atoi(argv[++i]);
			if (scale < 2 || scale > MAX_SCALE) {
				fprintf(stderr, "--scale %s: 2 .. %d\n", argv[i], MAX_SCALE);
				return 2;
			}
		} else if (!strcmp(a, "--pixfrac") && i + 1 < argc) {
			pixfrac = atof(argv[++i]);
			if (!(pixfrac > 0 && pixfrac <= 1)) {
				fprintf(stderr, "--pixfrac %s: above 0, at most 1\n", argv[i]);
				return 2;
			}
		} else if (!strcmp(a, "--threads") && i + 1 < argc) {
			threads = atoi(argv[++i]);
			threads = threads < 1 ? 1 : threads > MAX_THREADS ? MAX_THREADS : threads;
		} else if (!strcmp(a, "--selftest")) {
			self = true;
		} else if (!strcmp(a, "-h") || !strcmp(a, "--help")) {
			usage(stdout);
			return 0;
		} else if (a[0] == '-' && a[1]) {
			fprintf(stderr, "unknown option %s\n", a);
			usage(stderr);
			return 2;
		} else {
			shots[nshots++] = argv[i];
		}
	}
	if (self)
		return selftest(threads);
	if (nshots == 0) {
		usage(stderr);
		return 2;
	}
	if (steps_arg) {
		int n = 0, cap = 8;
		const char *p = steps_arg;

		steps = malloc((size_t)cap * sizeof *steps);
		while (steps && *p) {
			int x, y, used;

			while (*p == ' ' || *p == '\t')
				p++;
			if (!*p)
				break;
			if (sscanf(p, "%d,%d%n", &x, &y, &used) != 2) {
				fprintf(stderr, "--steps: \"%s\" is not x,y\n", p);
				return 2;
			}
			if (n == cap)
				steps = realloc(steps, (size_t)(cap *= 2) * sizeof *steps);
			if (!steps)
				break;
			steps[n][0] = x;
			steps[n][1] = y;
			n++;
			p += used;
		}
		if (!steps)
			return 3;
		if (n != nshots) {
			fprintf(stderr, "%d shots but %d offsets\n", nshots, n);
			return 2;
		}
	} else {
		const struct plan *pl = NULL;

		for (int k = 0; k < NPLANS && !pl; k++)
			if (plan_arg ? !strcmp(plans[k].name, plan_arg) : plans[k].n == nshots)
				pl = &plans[k];
		if (!pl && plan_arg) {
			fprintf(stderr, "--plan %s: no such plan (pixel4, grid5, grid3)\n", plan_arg);
			return 2;
		}
		if (!pl) {
			fprintf(stderr, "%d shots: no plan of that size ([4, 8, 16]); give --plan or --steps\n", nshots);
			return 2;
		}
		if (pl->n != nshots) {
			fprintf(stderr, "%d shots but plan %s has %d\n", nshots, pl->name, pl->n);
			return 2;
		}
		steps = (int (*)[2])pl->steps;
	}
	{
		struct source src = { .n = nshots, .paths = shots };

		r = merge_run(&src, (const int (*)[2])steps, search, threads, true, scale, pixfrac, &m);
	}
	if (r) {
		merge_free(&m);
		return r;
	}
	if (m.drizzle) {
		r = finish_drizzle(&m, out) ? 3 : 0;
		merge_free(&m);
		return r;
	}
	cubic = bicubic2x(m.first, m.w, m.h);
	if (!cubic) {
		merge_free(&m);
		return 3;
	}
	{
		size_t n = (size_t)m.ow * m.oh, reached = 0;

		for (size_t i = 0; i < n; i++)
			reached += m.wsum[i] > 0.25f;
		printf("  grid cells reached: %.1f%% with weight > 0.25\n", 100.0 * reached / n);
	}
	merge_finish(&m, cubic);
	stbi_write_png_compression_level = 1;
	r = write_outputs(out, &m, m.acc, cubic) ? 3 : 0;
	free(cubic);
	merge_free(&m);
	return r;
}
