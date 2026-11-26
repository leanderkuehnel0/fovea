/* First visible proof that the loader works: writes C:\FOVEA.LOG
   with the arguments the loader passed and the FOVEA task's stack use, then returns (the task ends).
   The E-M10 II build writes the same facts through the log library (card gate, append, flusher task). */
#include <fovea.h>

#define STACK_SIZE 0x4000u /* FOVEA task stack above FOVEA_REGION_END, 0xDEADBEEF-filled by the kernel */

static unsigned stack_untouched(void)
{
	const uint32_t *p = (const uint32_t *)FOVEA_REGION_END;
	while (p < (const uint32_t *)(FOVEA_REGION_END + STACK_SIZE) && *p == 0xDEADBEEFu)
		p++;
	return (uint32_t)p - FOVEA_REGION_END;
}

#if FOVEA_TARGET_EM10II
#include <log.h>

#define HELLO_WAIT_TICKS 5000 /* the flusher writes the first lines meanwhile */

static FOVEA_LOG_MODULE(hello_mod, "hello", FOVEA_LOG_INFO);

void plugin_main(uint32_t load_base, uint32_t image_size)
{
	int init = fovea_log_init(NULL);
	int task = fovea_log_task_start();
	struct fovea_log_stats st;

	fovea_log_info(&hello_mod, "fovea hello E-M10II: load base %08x, image size %u, core %u",
			load_base, image_size, FOVEA_CORE_ID());
	fovea_log_info(&hello_mod, "log init %d, flusher task %d", init, task);
	fw_OlyTaskSleep(HELLO_WAIT_TICKS);
	fovea_log_get_stats(&st);
	fovea_log_info(&hello_mod, "flushes %u, bytes %u, open fails %u, gate skipped %u", st.flushes,
			st.bytes, st.open_fail, st.gate_skipped);
	fovea_log_info(&hello_mod, "stack untouched %u of %u", stack_untouched(), STACK_SIZE);
}
#else
static char text[256];

static unsigned length(const char *s)
{
	unsigned n = 0;
	while (s[n])
		n++;
	return n;
}

void plugin_main(uint32_t load_base, uint32_t image_size)
{
	fw_dbg_puts("[hello] fovea payload running\n");
	void *fp = fw_rpc_fopen("C:\\FOVEA.LOG", "w");
	if (!fp) {
		fw_dbg_puts("[hello] cannot open C:\\FOVEA.LOG\n");
		return;
	}
	fw_sprintf(text, "fovea hello\r\nload base %08x\r\nimage size %u\r\nstack untouched %u of %u\r\n",
		   load_base, image_size, stack_untouched(), STACK_SIZE);
	fw_rpc_fwrite(text, 1, length(text), fp);
	fw_rpc_fclose(fp);
}
#endif
