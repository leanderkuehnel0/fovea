/* Shared by the gbemu simulator tests: a blank writable cartridge image and a gb around it. */
#ifndef T_GB_H
#define T_GB_H

#include "../../../sdk/projects/gbemu/gb.h"

#ifndef T_CHUNKS
#define T_CHUNKS 4u /* 32 KiB */
#endif
#define T_ENTRY 0x100u

uint32_t sim_exit_code = 99;

static uint8_t t_rom[T_CHUNKS * GB_ROM_CHUNK];
static const uint8_t *t_chunks[T_CHUNKS];
static uint8_t t_ram[GB_RAM_MAX];
static struct gb gb;

static inline void t_put(unsigned int addr, const uint8_t *code, unsigned int n)
{
	for (unsigned int i = 0; i < n; i++)
		t_rom[addr + i] = code[i];
}

/* A machine around t_rom with cartridge type `type` and RAM size code `ram_code`. */
static inline int t_init(unsigned int type, unsigned int ram_code)
{
	for (unsigned int i = 0; i < T_CHUNKS; i++)
		t_chunks[i] = t_rom + i * GB_ROM_CHUNK;
	t_rom[0x147] = (uint8_t)type;
	t_rom[0x149] = (uint8_t)ram_code;
	return gb_init(&gb, t_chunks, T_CHUNKS, t_ram, sizeof(t_ram));
}

/* A plain-ROM machine that starts in `code`. */
#define T_BOOT(code) (t_put(T_ENTRY, code, sizeof(code)), t_init(0, 0))

/* Runs `n` bytes of code followed by HALT from work RAM, keeping the registers. */
static inline void t_exec(const uint8_t *code, unsigned int n)
{
	for (unsigned int i = 0; i < n; i++)
		gb.wram[i] = code[i];
	gb.wram[n] = 0x76;
	gb.pc = 0xC000;
	gb.halted = 0;
	gb.ime = 0;
	gb_run_cycles(&gb, 200);
}

#endif
