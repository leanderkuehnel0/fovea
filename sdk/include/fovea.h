/* fovea plugin SDK. See sdk/README.md. */
#ifndef FOVEA_H
#define FOVEA_H

#include <stddef.h>
#include <stdint.h>

#include "fovea_fw.h"
#include "fovea_target.h"

/* FOVEA_LOAD_BASE (where the loader puts FOVEA.BIN) and FOVEA_REGION_END (payload incl. .bss ends
   here) are defined by the build from the target's target.toml. */

/* lib/string.c */
void *memcpy(void *restrict dst, const void *restrict src, size_t n);
void *memmove(void *dst, const void *src, size_t n);
void *memset(void *dst, int c, size_t n);
int memcmp(const void *a, const void *b, size_t n);

/* Implemented by the plugin; called once in the loader's FOVEA task (priority 11, 16 KiB stack)
   after .bss is cleared. Returning ends the task. Never busy-wait (watchdog, see README). */
void plugin_main(uint32_t load_base, uint32_t image_size);

/* Firmware services every target has, for plugins that name no firmware symbol themselves. The
   firmware.toml entries of OlyTaskSleep, rpc_fopen, rpc_fwrite, rpc_fclose and sprintf hold their
   exact semantics; the file functions are CPU0-only. */
static inline int fovea_task_sleep(int ticks)
{
	return fw_OlyTaskSleep(ticks);
}

static inline void *fovea_fopen(const char *path, const char *mode)
{
	return fw_rpc_fopen(path, mode);
}

static inline int fovea_fwrite(const void *buf, unsigned int size, unsigned int n, void *fp)
{
	return fw_rpc_fwrite(buf, size, n, fp);
}

static inline int fovea_fclose(void *fp)
{
	return fw_rpc_fclose(fp);
}

/* fw_sprintf: at most 8 variadic words. */
#define fovea_sprintf(...) fw_sprintf(__VA_ARGS__)

/* Task and interrupt helpers, implemented per target in fovea_target.h (E-PL3 only so far). */
/* Masks this core's interrupts; fovea_irq_restore(the result) undoes it. */
static inline uint32_t fovea_irq_save(void);
static inline void fovea_irq_restore(uint32_t psw);
/* A task running entry (FOVEA_TASK) at priority prio (lower runs first), stack from the heap: its
   id, < 0 on failure. */
static inline int fovea_task_create(const char *name, void (*entry)(void), int prio,
				     uint32_t stack_bytes);
/* Waits for fovea_task_wake or ticks (ms): 0 woken (also by a wakeup queued while running),
   FOVEA_TASK_ETIMEOUT. fovea_task_sleep does not take wakeups. */
static inline int fovea_task_wait(int ticks);
/* Wakes task id from fovea_task_wait, or queues it for its next wait; any task. 0 or < 0. */
static inline int fovea_task_wake(int id);

/*
 * FW_TIMER_NOW: free-running 30-bit counter at 1 MHz (counts down; this counts up), both
 * cores. FOVEA_TIMER_ELAPSED is the wrap-safe difference.
 */
#define FOVEA_TIMER_MASK 0x3FFFFFFFu
#define FOVEA_TIMER_NOW() (FOVEA_TIMER_MASK - *(volatile uint32_t *)FW_TIMER_NOW)
#define FOVEA_TIMER_ELAPSED(from, to) (((to) - (from)) & FOVEA_TIMER_MASK)

/* Volatile reads and writes of firmware memory at address a. */
static inline uint32_t fovea_rd8(uint32_t a)
{
	return *(const volatile uint8_t *)(uintptr_t)a;
}

static inline uint32_t fovea_rd16(uint32_t a)
{
	return *(const volatile uint16_t *)(uintptr_t)a;
}

static inline uint32_t fovea_rd32(uint32_t a)
{
	return *(const volatile uint32_t *)(uintptr_t)a;
}

static inline void fovea_wr8(uint32_t a, uint32_t v)
{
	*(volatile uint8_t *)(uintptr_t)a = (uint8_t)v;
}

static inline void fovea_wr16(uint32_t a, uint32_t v)
{
	*(volatile uint16_t *)(uintptr_t)a = (uint16_t)v;
}

static inline void fovea_wr32(uint32_t a, uint32_t v)
{
	*(volatile uint32_t *)(uintptr_t)a = v;
}

/* a lies in the cached DRAM window [FW_DRAM_START, FW_DRAM_END) or its uncached alias
   (FOVEA_UNCACHED) and is a multiple of align, a power of two. */
static inline bool fovea_dram_ptr(uint32_t a, uint32_t align)
{
	uint32_t size = FW_DRAM_END - FW_DRAM_START;

	return !(a & (align - 1)) && (a - FW_DRAM_START < size ||
				      a - (uint32_t)FOVEA_UNCACHED(FW_DRAM_START) < size);
}

/* The cached DRAM window's start and the firmware image's start: the firmware's RAM lies between
   them (for scans over all of it). */
static inline uint32_t fovea_dram_start(void)
{
	return FW_DRAM_START;
}

static inline uint32_t fovea_dram_image_start(void)
{
	return FW_IMAGE_START;
}

/* Target: nonzero if this boot was started by plugging in the USB cable. The runtime then returns
   without calling plugin_main, unless plugin.toml sets run_on_usb = true (README, Startup). */
int fovea_usb_attached(void);

/* Target, CPU0 task context (README, Startup and USB boots; unproven on the camera): the USB cable
   is in now (a plugged-in cable switches a running camera to USB in place). */
bool fovea_usb_cable_present(void) FOVEA_CPU0_ONLY("fovea_usb_cable_present");
/* Target, CPU0 task context: the camera has the card mounted (the cable is not checked). */
bool fovea_card_mounted(void) FOVEA_CPU0_ONLY("fovea_card_mounted");
/* CPU0 task context: no cable seen this boot and the card mounted; once a cable was seen it stays
   false until power-off. Plugins that write files check it before each open/write/close batch
   (README). */
bool fovea_card_io_allowed(void) FOVEA_CPU0_ONLY("fovea_card_io_allowed");
/* A cable was seen by fovea_card_io_allowed this boot: the gate stays closed until power-off. */
bool fovea_card_usb_seen(void);

/* Hooks (README, Hooks): FOVEA_HOOK(name, fn) makes `fn` the replacement of firmware function
   `name`, which plugin.toml must list in `hooks` (top level or a [capabilities.<cap>] table). `fn`
   has the signature fw_hook_<name>_fn and may call the original as FOVEA_ORIG(name)(...), which
   is fw_orig_<name>. Nothing changes until fovea_hook_install. */
#define FOVEA_HOOK(name, fn) FOVEA_HOOK_##name(fn)
#define FOVEA_ORIG(name) fw_orig_##name

/* Descriptor of a hook (fovea_hook_<name>, generated from firmware.toml by fovea's fwapi.hook_asm,
   which emits this layout). Installed with fovea_hook_install (arch/<camera>/hooks.c). */
struct fovea_hook {
	uint32_t entry;       /* firmware function; its first 5 bytes become `jmp stub` */
	uint32_t stub;        /* generated entry stub */
	uint32_t installed;
	uint8_t length;       /* bytes of original[] that must be at the entry */
	uint8_t original[16]; /* stock entry bytes, also the trampoline's relocated instructions */
};

#define FOVEA_HOOK_EBYTES (-1)  /* the entry does not hold the expected bytes: nothing was written */
#define FOVEA_HOOK_EVERIFY (-2) /* the entry did not read back as written */

/* Patch / restore the entry of hook (&fovea_hook_<name>). 0 on success or if already in that
   state, else FOVEA_HOOK_E*. Call from a task, never from a hook. */
int fovea_hook_install(struct fovea_hook *hook);
int fovea_hook_remove(struct fovea_hook *hook);

/* Callbacks and slots (README, Callbacks and slots). FOVEA_CALLBACK(sig, fn), at file scope
   after fn, makes `fn` (signature fw_cb_<sig>_fn) callable by the firmware with callback convention
   `sig`; FOVEA_CB(sig, fn) is then its firmware-callable address. fw_call_<sig>(addr, ...) calls a
   firmware function pointer with that convention. */
#define FOVEA_CALLBACK(sig, fn) FOVEA_CALLBACK_##sig(fn)
#define FOVEA_CB(sig, fn) ((uint32_t)fovea_cb_##sig##_##fn)

/* For a slot plugin.toml lists in `slots`: FOVEA_SLOT_REPLACE(slot, fn) stores FOVEA_CB(<its sig>,
   fn) in the slot (fn must be bound with FOVEA_CALLBACK), fovea_slot_restore(&fovea_slot_<slot>)
   puts the stock value back; fw_orig_<slot>(...) calls the stock value. Both return 0 on success
   or if already in that state, else FOVEA_SLOT_E*. Call them from a task. */
#define FOVEA_SLOT_REPLACE(slot, fn) FOVEA_SLOT_REPLACE_##slot(fn)

#define FOVEA_SLOT_EVALUE (-1)  /* the word did not hold the expected value: nothing was written */
#define FOVEA_SLOT_EVERIFY (-2) /* the word did not read back as written */
#define FOVEA_SLOT_EBUSY (-3)   /* already replaced with something else: restore first */

int fovea_slot_replace(struct fovea_slot *slot, uint32_t fn);
int fovea_slot_restore(struct fovea_slot *slot);

#endif
