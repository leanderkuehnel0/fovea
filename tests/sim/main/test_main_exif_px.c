/* The main plugin's EXIF values (sdk/projects/main/main_exif_px.c) in the GDB simulator, with
   ../hooks/sim_start.S. plugin_main sets sim_exit_code to the failure bit mask (0 = pass):
     1   256 x APEX: f/1 and below 0, f/1.4 249, f/1.8 434, f/2 512, f/2.8 761, f/4 1024, f/8
         1536, f/16 2048, f/22 2283 (512 log2 N rounded); rising over f/1.1 .. f/64
     2   rational and u16 bytes little-endian, nothing written past them
     4   text: space padded with a NUL last (ImageDescription), NUL padded (LensModel), cut to
         n - 1, nothing written past n
     8   lens names: "Manual 50mm F1.8", "Manual 42.5mm F0.95", "Manual 9mm F8", "Manual 7.5mm"
         without an aperture, cut to n - 1 with a NUL
     16  look names: the label at 100 %, "label 70%" below, cut with a NUL */
#include <stdint.h>
#include "../../../sdk/projects/main/main_exif_px.h"

uint32_t sim_exit_code = 99;

static uint8_t t_buf[48];
static char t_s[48];

static int t_eq(const char *a, const char *b)
{
	while (*a && *a == *b) {
		a++;
		b++;
	}
	return *a == *b;
}

static void t_fill(void)
{
	for (unsigned int i = 0; i < sizeof(t_buf); i++)
		t_buf[i] = 0xEE;
}

void plugin_main(uint32_t load_base, uint32_t image_size)
{
	static const uint32_t f[] = { 140, 180, 200, 280, 400, 800, 1600, 2200 };
	static const uint32_t want[] = { 249, 434, 512, 761, 1024, 1536, 2048, 2283 };
	int fail = 0;
	uint32_t prev = 0;

	(void)load_base;
	(void)image_size;

	if (main_exif_apex256(95) || main_exif_apex256(100) || main_exif_apex256(0))
		fail |= 1;
	for (unsigned int i = 0; i < sizeof(f) / sizeof(f[0]); i++)
		if (main_exif_apex256(f[i]) != want[i])
			fail |= 1;
	for (uint32_t v = 110; v <= 6400; v += 10) {
		uint32_t a = main_exif_apex256(v);

		if (a <= prev)
			fail |= 1;
		prev = a;
	}

	t_fill();
	main_exif_rational(t_buf, 0x12345678u, 10);
	if (t_buf[0] != 0x78 || t_buf[3] != 0x12 || t_buf[4] != 10 || t_buf[5] || t_buf[7] ||
	    t_buf[8] != 0xEE)
		fail |= 2;
	t_fill();
	main_exif_u16(t_buf, 434);
	if (t_buf[0] != (434 & 0xFF) || t_buf[1] != 434 >> 8 || t_buf[2] != 0xEE)
		fail |= 2;

	t_fill();
	main_exif_text(t_buf, 32, "Reggie Portra", ' ');
	if (t_buf[0] != 'R' || t_buf[12] != 'a' || t_buf[13] != ' ' || t_buf[30] != ' ' ||
	    t_buf[31] != 0 || t_buf[32] != 0xEE)
		fail |= 4;
	t_fill();
	main_exif_text(t_buf, 32, "Manual 50mm F1.8", 0);
	if (t_buf[15] != '8' || t_buf[16] || t_buf[31] || t_buf[32] != 0xEE)
		fail |= 4;
	t_fill();
	main_exif_text(t_buf, 8, "0123456789", ' ');
	if (t_buf[6] != '6' || t_buf[7] != 0 || t_buf[8] != 0xEE)
		fail |= 4;

	if (main_exif_lens_name(t_s, 32, 500, 180) != 16 || !t_eq(t_s, "Manual 50mm F1.8"))
		fail |= 8;
	main_exif_lens_name(t_s, 32, 425, 95);
	if (!t_eq(t_s, "Manual 42.5mm F0.95"))
		fail |= 8;
	main_exif_lens_name(t_s, 32, 90, 800);
	if (!t_eq(t_s, "Manual 9mm F8"))
		fail |= 8;
	main_exif_lens_name(t_s, 32, 75, 0);
	if (!t_eq(t_s, "Manual 7.5mm"))
		fail |= 8;
	if (main_exif_lens_name(t_s, 10, 500, 180) != 9 || !t_eq(t_s, "Manual 50"))
		fail |= 8;

	main_exif_look_name(t_s, 32, "Reggie Portra", 100);
	if (!t_eq(t_s, "Reggie Portra"))
		fail |= 16;
	main_exif_look_name(t_s, 32, "Reggie Portra", 70);
	if (!t_eq(t_s, "Reggie Portra 70%"))
		fail |= 16;
	if (main_exif_look_name(t_s, 6, "Reggie Portra", 70) != 5 || !t_eq(t_s, "Reggi"))
		fail |= 16;

	sim_exit_code = (uint32_t)fail;
}
