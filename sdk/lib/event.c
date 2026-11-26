/*
 * APPEVENT interception (sdk/docs/event.md). The SDK's appevent_post hook runs every posted event
 * through the plugin's handlers in prio order, then posts what is left through the stock entry.
 * Everything hangs off fovea_event_install's reference to the hook descriptor, so a plugin that
 * never installs links none of it.
 */
#include <event.h>


FOVEA_LOG_MODULE(fovea_event_log, "event", FOVEA_LOG_INFO);

static struct {
	struct fovea_event_handler *head;
	volatile unsigned int depth;	/* dispatches in progress, all CPU0 tasks */
	bool nested_logged;
	volatile struct fovea_event_stats st;
} evl;

/* No cache coherency: a CPU1 entry writes only this line, uncached, never evl's. */
static FOVEA_SHARED uint32_t evl_cpu1;

static uint32_t irq_save(void)
{
	uint32_t psw = fw_psw_get();

	fw_irq_disable_all();
	return psw;
}

static int run_chain(struct fovea_event *ev)
{
	for (struct fovea_event_handler *h = evl.head; h; h = h->private.next) {
		if (!h->enabled)
			continue;
		h->private.seen++;
		if (h->fn(ev, h->arg) == FOVEA_EVENT_PASS)
			continue;
		h->private.consumed++;
		evl.st.consumed++;
		return 0;
	}
	return fw_orig_appevent_post(ev->event, ev->param, ev->flag);
}

int fovea_event_dispatch(uint32_t event, uint32_t param, uint32_t flag)
{
	struct fovea_event ev = { event, param, flag };
	unsigned int depth;
	uint32_t psw;
	int r;

	if (FOVEA_CORE_ID() != 0) {
		(*FOVEA_SHARED_PTR(evl_cpu1))++;
		return fw_orig_appevent_post(event, param, flag);
	}
	evl.st.events++;
	psw = irq_save();
	depth = evl.depth++;
	fw_irq_mask_restore(psw);
	if (depth) {
		evl.st.nested++;
		if (!evl.nested_logged) {
			evl.nested_logged = true;
			fovea_log_warn(&fovea_event_log, "nested entry, depth %u, event %08x", depth,
					event);
		}
	}
	if (depth >= FOVEA_EVENT_DEPTH_MAX) {
		evl.st.bypassed++;
		r = fw_orig_appevent_post(event, param, flag);
	} else {
		r = run_chain(&ev);
	}
	psw = irq_save();
	evl.depth--;
	fw_irq_mask_restore(psw);
	return r;
}

static int event_hook(unsigned int event, unsigned int param, unsigned int flag)
{
	return fovea_event_dispatch(event, param, flag);
}
FOVEA_HOOK(appevent_post, event_hook);

int fovea_event_add(struct fovea_event_handler *h)
{
	struct fovea_event_handler **pp;
	uint32_t psw;

	if (!h->fn) {
		fovea_log_err(&fovea_event_log, "add %s: no fn", h->name);
		return FOVEA_EVENT_EARG;
	}
	psw = irq_save();
	for (pp = &evl.head; *pp && *pp != h && (*pp)->prio <= h->prio; pp = &(*pp)->private.next)
		;
	if (*pp == h) {
		fw_irq_mask_restore(psw);
		fovea_log_err(&fovea_event_log, "add %s: already registered", h->name);
		return FOVEA_EVENT_EBUSY;
	}
	h->private.next = *pp;
	h->private.seen = 0;
	h->private.consumed = 0;
	__asm__ volatile("" ::: "memory");	/* a preempting hook sees the node complete */
	*pp = h;
	fw_irq_mask_restore(psw);
	return 0;
}

int fovea_event_install(void)
{
	int r = fovea_hook_install(&fovea_hook_appevent_post);

	fovea_log_info(&fovea_event_log, "install %d", r);
	return r ? FOVEA_EVENT_EHOOK : 0;
}

int fovea_event_remove(void)
{
	int r = fovea_hook_remove(&fovea_hook_appevent_post);

	fovea_log_info(&fovea_event_log, "remove %d", r);
	return r ? FOVEA_EVENT_EHOOK : 0;
}

int fovea_event_inject(uint32_t event, uint32_t param, uint32_t flag)
{
	evl.st.injected++;
	return fw_orig_appevent_post(event, param, flag);
}

void fovea_event_get_stats(struct fovea_event_stats *st)
{
	*st = evl.st;
	st->cpu1 = *FOVEA_SHARED_PTR(evl_cpu1);
}
