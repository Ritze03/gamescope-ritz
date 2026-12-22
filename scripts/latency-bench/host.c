// Latency-bench host compositor: a virtual fixed-refresh display on wlroots' headless backend.
//
// It keeps its own refresh grid on CLOCK_MONOTONIC (wlroots' headless output timer counts whole
// milliseconds, so it is not used), latches the newest committed buffers --latch-us before each
// grid point, reports wp_presentation "presented" and frame callbacks at the grid point, injects
// relative pointer motion at random phases and reads the client's marker out of what it latched.
// A surface with the wp_tearing_control "async" hint is shown as soon as the GPU work it had at
// commit time is done (--force-tear: every commit, as a window rule that forces tearing does;
// --no-tear: none, as a host that never binds the hint). Other host kinds:
//   --vrr         a picture is shown at max(commit, last flip + one period), feedback refresh 0;
//   --flip-queue  one flip in flight: what is committed after the latch is taken right after the
//                 flip and shown one refresh later, as Hyprland and wlroots do when late;
//   --fences commit  the GPU-finished test uses the fences the buffers had at commit time
//                 (default: the buffers' fences at latch time). Both are counted.
//
// Log lines: "I n t0" (motion injected), "F t3 t4 l0..l13" (picture presented: t3 = commit,
// t4 = shown, then the 14 marker levels 0-255), "T" (tearing hint seen), "D refreshes commits
// latches unready unready_commit" (while sampling; unready = GPU not done at latch time by the
// fences the buffer has then, unready_commit = by the fences it had at commit time), "END n".
// Times are ns, CLOCK_MONOTONIC.
#include <drm_fourcc.h>
#include <getopt.h>
#include <linux/dma-buf.h>
#include <linux/sync_file.h>
#include <sys/ioctl.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/timerfd.h>
#include <time.h>
#include <unistd.h>
#include <wayland-server-core.h>
#include <wayland-server-protocol.h>
#include <wlr/backend.h>
#include <wlr/backend/headless.h>
#include <wlr/interfaces/wlr_keyboard.h>
#include <wlr/render/allocator.h>
#include <wlr/render/wlr_renderer.h>
#include <wlr/render/wlr_texture.h>
#include <wlr/types/wlr_buffer.h>
#include <wlr/types/wlr_compositor.h>
#include <wlr/types/wlr_data_device.h>
#include <wlr/types/wlr_linux_dmabuf_v1.h>
#include <wlr/types/wlr_output.h>
#include <wlr/types/wlr_pointer_constraints_v1.h>
#include <wlr/types/wlr_presentation_time.h>
#include <wlr/types/wlr_relative_pointer_v1.h>
#include <wlr/types/wlr_seat.h>
#include <wlr/types/wlr_single_pixel_buffer_v1.h>
#include <wlr/types/wlr_subcompositor.h>
#include <wlr/types/wlr_tearing_control_v1.h>
#include <wlr/types/wlr_viewporter.h>
#include <wlr/types/wlr_xdg_decoration_v1.h>
#include <wlr/types/wlr_xdg_shell.h>
#include <wlr/util/log.h>
#include <xkbcommon/xkbcommon.h>

#include "marker.h"

#define MAX_SURF 32

static struct wl_display *display;
static struct wlr_output *output;
static struct wlr_seat *seat;
static struct wlr_relative_pointer_manager_v1 *relative;
static struct wlr_tearing_control_manager_v1 *tearing;
static struct wlr_surface *root; // the one toplevel
static FILE *logf_;

static int width = 1920, height = 1080, samples = 120, allow_tear = 1;
static int force_tear, vrr, flip_queue, commit_fences;
static int fence_fd = -1, vrr_fd;              // the newest commit's merged GPU fences; VRR flip timer
static struct wl_event_source *fence_source;   // while a shown-at-once commit waits for them
static uint64_t last_flip;
static unsigned n_unready_commit;
static double hz = 280.0, settle = 6.0, gap_lo = 40, gap_hi = 70, timeout_s = 90;
static uint64_t period, latch_lead = 500000, grid0, vblank_n;
static int vblank_fd, inject_fd, dirty, at_vblank;
static uint64_t commit_ns, start_ns, ready_ns;
static int injected, cooldown, saw_tear;
static unsigned n_refresh, n_commit, n_latch, n_unready; // while sampling

static struct wlr_buffer *held[MAX_SURF];
static int nheld;
static struct wlr_presentation_feedback *fb[MAX_SURF];
static int nfb;
static int have_frame; // a latched frame waits for its grid point
static uint64_t frame_commit;
static int frame_levels[MARKER_CELLS], frame_ok;

static uint64_t now_ns(void)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec * 1000000000ull + t.tv_nsec;
}

static void arm(int fd, uint64_t at)
{
	struct itimerspec its = { .it_value = { at / 1000000000ull, at % 1000000000ull } };
	timerfd_settime(fd, TFD_TIMER_ABSTIME, &its, NULL);
}

// ---- surface tree ----

struct surf { struct wlr_surface *s; int x, y; };
struct tree { struct surf v[MAX_SURF]; int n; };

static void collect(struct wlr_surface *s, int x, int y, void *data)
{
	struct tree *t = data;
	if (t->n < MAX_SURF)
		t->v[t->n++] = (struct surf){ s, x, y };
}

static int buffer_ready(struct wlr_buffer *b)
{
	struct wlr_client_buffer *cb = wlr_client_buffer_get(b);
	struct wlr_dmabuf_attributes a;
	if (!cb || !cb->source || !wlr_buffer_get_dmabuf(cb->source, &a))
		return 1;
	for (int i = 0; i < a.n_planes; i++) {
		struct pollfd p = { .fd = a.fd[i], .events = POLLIN };
		if (poll(&p, 1, 0) == 0)
			return 0;
	}
	return 1;
}

// The GPU work pending on the tree's buffers right now, as one sync file (-1: none).
static int export_fences(const struct tree *t)
{
	int merged = -1;
	for (int i = 0; i < t->n; i++) {
		struct wlr_client_buffer *cb = t->v[i].s->buffer;
		struct wlr_dmabuf_attributes a;
		if (!cb || !cb->source || !wlr_buffer_get_dmabuf(cb->source, &a))
			continue;
		for (int p = 0; p < a.n_planes; p++) {
			struct dma_buf_export_sync_file e = { .flags = DMA_BUF_SYNC_READ, .fd = -1 };
			if (ioctl(a.fd[p], DMA_BUF_IOCTL_EXPORT_SYNC_FILE, &e))
				continue;
			if (merged < 0) {
				merged = e.fd;
				continue;
			}
			struct sync_merge_data m = { .name = "bench", .fd2 = e.fd };
			if (!ioctl(merged, SYNC_IOC_MERGE, &m)) {
				close(merged);
				merged = m.fence;
			}
			close(e.fd);
		}
	}
	return merged;
}

static int fence_done(int fd)
{
	struct pollfd p = { .fd = fd, .events = POLLIN };
	return fd < 0 || poll(&p, 1, 0) != 0;
}

// Marker levels from the topmost surface that shows the marker row.
static int read_marker(const struct tree *t, int *levels)
{
	const int rw = root->current.width, rh = root->current.height;
	const double y = MARKER_SAMPLE_Y * rh;
	static uint32_t row[16384];
	for (int i = t->n - 1; i >= 0; i--) {
		struct wlr_surface *s = t->v[i].s;
		struct wlr_texture *tex = s->buffer ? s->buffer->texture : NULL;
		if (!tex || tex->width < 16 || tex->width > 16384)
			continue;
		struct wlr_fbox src;
		wlr_surface_get_buffer_source_box(s, &src);
		const double sy = y - t->v[i].y, x0 = MARKER_X0 * rw - t->v[i].x, x1 = MARKER_X1 * rw - t->v[i].x;
		if (x0 < 0 || x1 > s->current.width || sy < 0 || sy >= s->current.height)
			continue;
		const struct wlr_box box = { 0, (int)(src.y + sy / s->current.height * src.height), tex->width, 1 };
		struct wlr_texture_read_pixels_options o = {
			.data = row, .format = DRM_FORMAT_ARGB8888, .stride = tex->width * 4, .src_box = box,
		};
		if (!wlr_texture_read_pixels(tex, &o))
			continue;
		for (int c = 0; c < MARKER_CELLS; c++) {
			const double x = x0 + (x1 - x0) * (c + 0.5) / MARKER_CELLS;
			const int px = (int)(src.x + x / s->current.width * src.width);
			int sum = 0;
			for (int k = -2; k <= 2; k++) {
				const uint32_t v = row[px + k];
				sum += ((v >> 16 & 255) + (v >> 8 & 255) + (v & 255)) / 3;
			}
			levels[c] = sum / 5;
		}
		// An overlay plane that is empty here reads as black on both reference cells.
		if (levels[MARKER_BITS] - levels[MARKER_BITS + 1] > 60)
			return 1;
	}
	return 0;
}

// Take the current state of the tree as the picture to show next. by_commit: judge "GPU done" by
// the commit-time fences.
static void latch(int by_commit)
{
	if (!dirty || !root)
		return;
	struct tree t = { .n = 0 };
	wlr_surface_for_each_surface(root, collect, &t);
	int ready_now = 1;
	for (int i = 0; i < t.n; i++)
		if (t.v[i].s->buffer && !buffer_ready(&t.v[i].s->buffer->base))
			ready_now = 0;
	const int ready_commit = fence_done(fence_fd);
	n_unready += injected > 0 && !ready_now;
	n_unready_commit += injected > 0 && !ready_commit;
	if (!(by_commit ? ready_commit : ready_now))
		return; // GPU not done: this refresh is missed
	for (int i = 0; i < nheld; i++)
		wlr_buffer_unlock(held[i]);
	nheld = 0;
	for (int i = 0; i < nfb; i++)
		wlr_presentation_feedback_destroy(fb[i]); // superseded before it was shown
	nfb = 0;
	for (int i = 0; i < t.n; i++) {
		if (t.v[i].s->buffer)
			held[nheld++] = wlr_buffer_lock(&t.v[i].s->buffer->base);
		struct wlr_presentation_feedback *f = wlr_presentation_surface_sampled(t.v[i].s);
		if (f)
			fb[nfb++] = f;
	}
	n_latch += injected > 0;
	frame_ok = read_marker(&t, frame_levels);
	frame_commit = commit_ns;
	have_frame = 1;
	dirty = 0;
}

static int marker_id(const int *l)
{
	const int black = l[MARKER_BITS + 1], white = l[MARKER_BITS];
	int gray = 0;
	for (int i = 0; i < MARKER_BITS; i++)
		if (2 * (l[i] - black) > white - black)
			gray |= 1 << i;
	int n = 0;
	for (; gray; gray >>= 1)
		n ^= gray;
	return n;
}

static void present(uint64_t t4, int vsync)
{
	struct wlr_presentation_event ev = {
		.output = output, .tv_sec = t4 / 1000000000ull, .tv_nsec = t4 % 1000000000ull,
		.refresh = vrr ? 0 : period, .seq = vblank_n,
		.flags = 4u | (vsync ? 1u | 2u : 0u), // wp_presentation: hw_completion | vsync | hw_clock
	};
	for (int i = 0; i < nfb; i++) {
		wlr_presentation_feedback_send_presented(fb[i], &ev);
		wlr_presentation_feedback_destroy(fb[i]);
	}
	nfb = 0;
	if (!have_frame)
		return;
	have_frame = 0;
	if (!frame_ok)
		return;
	fprintf(logf_, "F %llu %llu", (unsigned long long)frame_commit, (unsigned long long)t4);
	for (int i = 0; i < MARKER_CELLS; i++)
		fprintf(logf_, " %d", frame_levels[i]);
	fputc('\n', logf_);
	if (!ready_ns && marker_id(frame_levels) == 0) {
		ready_ns = now_ns();
		arm(inject_fd, ready_ns + (uint64_t)(settle * 1e9));
	}
}

static void frame_done(struct wlr_surface *s, int x, int y, void *data)
{
	wlr_surface_send_frame_done(s, data);
}

static void enter_output(struct wlr_surface *s, int x, int y, void *data)
{
	wlr_surface_send_enter(s, output);
}

static int on_vblank(int fd, uint32_t mask, void *data)
{
	uint64_t exp;
	if (read(fd, &exp, 8) != 8)
		return 0;
	const uint64_t v = grid0 + vblank_n * period;
	if (!at_vblank) {
		// Not while a shown-at-once commit waits for its fences, nor with a flip pending.
		if (!vrr && !fence_source && !(flip_queue && have_frame))
			latch(commit_fences);
		at_vblank = 1;
		arm(fd, v);
		return 0;
	}
	n_refresh += injected > 0;
	if (!vrr) {
		present(v, 1);
		if (flip_queue && !fence_source)
			latch(commit_fences); // committed too late for this flip: queued for the next
	}
	if (root) {
		struct timespec ts = { v / 1000000000ull, v % 1000000000ull };
		wlr_surface_for_each_surface(root, frame_done, &ts);
	}
	const uint64_t now = now_ns();
	do
		vblank_n++;
	while (grid0 + vblank_n * period - latch_lead <= now);
	at_vblank = 0;
	arm(fd, grid0 + vblank_n * period - latch_lead);
	if (now - start_ns > timeout_s * 1e9) {
		fprintf(stderr, "bench-host: timeout\n");
		wl_display_terminate(display);
	}
	return 0;
}

static int on_inject(int fd, uint32_t mask, void *data)
{
	uint64_t exp;
	if (read(fd, &exp, 8) != 8)
		return 0;
	if (injected >= samples) {
		if (++cooldown > 1) {
			fprintf(logf_, "D %u %u %u %u %u\n", n_refresh, n_commit, n_latch, n_unready, n_unready_commit);
			fprintf(logf_, "END %d\n", injected);
			wl_display_terminate(display);
		} else
			arm(fd, now_ns() + 500000000ull);
		return 0;
	}
	const uint64_t t0 = now_ns();
	const double dx = (injected & 1) ? -8 : 8;
	wlr_relative_pointer_manager_v1_send_relative_motion(relative, seat, t0 / 1000, dx, 0, dx, 0);
	wlr_seat_pointer_notify_frame(seat);
	wl_display_flush_clients(display);
	fprintf(logf_, "I %d %llu\n", ++injected, (unsigned long long)t0);
	arm(fd, t0 + (uint64_t)((gap_lo + (gap_hi - gap_lo) * drand48()) * 1e6));
	return 0;
}

// ---- shown at once (tearing) and VRR ----

static void vrr_flip(void)
{
	latch(1);
	if (!have_frame)
		return;
	last_flip = now_ns();
	n_refresh += injected > 0;
	present(last_flip, 1);
}

// The newest commit's GPU work is done.
static void show_now(int tear)
{
	if (tear) {
		latch(1);
		if (!dirty) {
			last_flip = now_ns();
			present(last_flip, 0);
		}
	} else if (now_ns() >= last_flip + period)
		vrr_flip();
	else
		arm(vrr_fd, last_flip + period);
}

static int on_fence(int tear)
{
	wl_event_source_remove(fence_source);
	fence_source = NULL;
	show_now(tear);
	wl_display_flush_clients(display);
	return 0;
}

static int on_fence_tear(int fd, uint32_t mask, void *data)
{
	return on_fence(1);
}

static int on_fence_vrr(int fd, uint32_t mask, void *data)
{
	return on_fence(0);
}

static int on_vrr(int fd, uint32_t mask, void *data)
{
	uint64_t exp;
	if (read(fd, &exp, 8) != 8 || fence_source)
		return 0; // the newer commit's fences will flip it
	vrr_flip();
	return 0;
}

// ---- protocol glue ----

struct surface_ctx { struct wlr_surface *s; struct wl_listener commit, destroy; };

static void on_commit(struct wl_listener *l, void *data)
{
	struct surface_ctx *c = wl_container_of(l, c, commit);
	if (!root || wlr_surface_get_root_surface(c->s) != root)
		return;
	wlr_surface_for_each_surface(root, enter_output, NULL);
	if (!wlr_surface_has_buffer(root))
		return;
	commit_ns = now_ns();
	dirty = 1;
	n_commit += c->s == root && injected > 0;
	const int hint = wlr_tearing_control_manager_v1_surface_hint_from_surface(tearing, c->s) == WP_TEARING_CONTROL_V1_PRESENTATION_HINT_ASYNC;
	if (hint && !saw_tear++)
		fprintf(logf_, "T\n");
	const int tear = allow_tear && (hint || force_tear);
	// gamescope commits the subsurfaces first and the toplevel (which carries the hint) last.
	if (c->s != root)
		return;
	if (fence_source) {
		wl_event_source_remove(fence_source); // superseded: the newest commit wins
		fence_source = NULL;
	}
	if (fence_fd >= 0)
		close(fence_fd);
	struct tree t = { .n = 0 };
	wlr_surface_for_each_surface(root, collect, &t);
	fence_fd = export_fences(&t);
	if (!tear && !vrr)
		return;
	if (fence_done(fence_fd))
		show_now(tear);
	else
		fence_source = wl_event_loop_add_fd(wl_display_get_event_loop(display), fence_fd, WL_EVENT_READABLE,
			tear ? on_fence_tear : on_fence_vrr, NULL);
}

static void on_surface_destroy(struct wl_listener *l, void *data)
{
	struct surface_ctx *c = wl_container_of(l, c, destroy);
	if (c->s == root)
		root = NULL;
	wl_list_remove(&c->commit.link);
	wl_list_remove(&c->destroy.link);
	free(c);
}

static void on_new_surface(struct wl_listener *l, void *data)
{
	struct surface_ctx *c = calloc(1, sizeof(*c));
	c->s = data;
	c->commit.notify = on_commit;
	wl_signal_add(&c->s->events.commit, &c->commit);
	c->destroy.notify = on_surface_destroy;
	wl_signal_add(&c->s->events.destroy, &c->destroy);
}

struct top_ctx { struct wlr_xdg_toplevel *t; struct wlr_xdg_toplevel_decoration_v1 *deco; struct wl_listener commit, map, destroy; };

static void on_top_commit(struct wl_listener *l, void *data)
{
	struct top_ctx *c = wl_container_of(l, c, commit);
	if (!c->t->base->initial_commit)
		return;
	wlr_xdg_toplevel_set_size(c->t, width, height);
	wlr_xdg_toplevel_set_fullscreen(c->t, true);
	wlr_xdg_toplevel_set_activated(c->t, true);
	if (c->deco)
		wlr_xdg_toplevel_decoration_v1_set_mode(c->deco, WLR_XDG_TOPLEVEL_DECORATION_V1_MODE_SERVER_SIDE);
}

static void on_top_map(struct wl_listener *l, void *data)
{
	struct top_ctx *c = wl_container_of(l, c, map);
	root = c->t->base->surface;
	wlr_surface_for_each_surface(root, enter_output, NULL);
	wlr_seat_pointer_notify_enter(seat, root, width / 2, height / 2);
	wlr_seat_pointer_notify_frame(seat);
	struct wlr_keyboard *k = wlr_seat_get_keyboard(seat);
	wlr_seat_keyboard_notify_enter(seat, root, NULL, 0, &k->modifiers);
}

static void on_top_destroy(struct wl_listener *l, void *data)
{
	struct top_ctx *c = wl_container_of(l, c, destroy);
	wl_list_remove(&c->commit.link);
	wl_list_remove(&c->map.link);
	wl_list_remove(&c->destroy.link);
	free(c);
}

static void on_new_toplevel(struct wl_listener *l, void *data)
{
	struct top_ctx *c = calloc(1, sizeof(*c));
	c->t = data;
	c->t->base->data = c;
	c->commit.notify = on_top_commit;
	wl_signal_add(&c->t->base->surface->events.commit, &c->commit);
	c->map.notify = on_top_map;
	wl_signal_add(&c->t->base->surface->events.map, &c->map);
	c->destroy.notify = on_top_destroy;
	wl_signal_add(&c->t->events.destroy, &c->destroy);
}

static void on_new_decoration(struct wl_listener *l, void *data)
{
	struct wlr_xdg_toplevel_decoration_v1 *d = data;
	struct top_ctx *c = d->toplevel->base->data;
	c->deco = d;
	if (d->toplevel->base->initialized)
		wlr_xdg_toplevel_decoration_v1_set_mode(d, WLR_XDG_TOPLEVEL_DECORATION_V1_MODE_SERVER_SIDE);
}

static void on_new_constraint(struct wl_listener *l, void *data)
{
	wlr_pointer_constraint_v1_send_activated(data);
}

static struct wl_listener l_surface = { .notify = on_new_surface }, l_toplevel = { .notify = on_new_toplevel },
	l_deco = { .notify = on_new_decoration }, l_constraint = { .notify = on_new_constraint };

int main(int argc, char **argv)
{
	const char *logpath = "host.log";
	static const struct option opts[] = {
		{ "width", 1, 0, 'w' }, { "height", 1, 0, 'h' }, { "refresh", 1, 0, 'r' }, { "latch-us", 1, 0, 'l' },
		{ "samples", 1, 0, 'n' }, { "settle", 1, 0, 's' }, { "timeout", 1, 0, 't' }, { "log", 1, 0, 'o' },
		{ "no-tear", 0, 0, 'T' }, { "force-tear", 0, 0, 'F' }, { "vrr", 0, 0, 'V' }, { "flip-queue", 0, 0, 'Q' },
		{ "fences", 1, 0, 'f' }, { 0 },
	};
	for (int c; (c = getopt_long(argc, argv, "", opts, NULL)) != -1;) {
		if (c == 'w') width = atoi(optarg);
		else if (c == 'h') height = atoi(optarg);
		else if (c == 'r') hz = atof(optarg);
		else if (c == 'l') latch_lead = atoll(optarg) * 1000ull;
		else if (c == 'n') samples = atoi(optarg);
		else if (c == 's') settle = atof(optarg);
		else if (c == 't') timeout_s = atof(optarg);
		else if (c == 'o') logpath = optarg;
		else if (c == 'T') allow_tear = 0;
		else if (c == 'F') force_tear = 1;
		else if (c == 'V') vrr = 1;
		else if (c == 'Q') flip_queue = 1;
		else if (c == 'f') commit_fences = !strcmp(optarg, "commit");
		else return 2;
	}
	period = (uint64_t)(1e9 / hz + 0.5);
	srand48(now_ns() ^ getpid());
	logf_ = fopen(logpath, "w");
	if (!logf_) { perror(logpath); return 1; }
	setvbuf(logf_, NULL, _IOLBF, 0);
	wlr_log_init(WLR_ERROR, NULL);

	display = wl_display_create();
	struct wl_event_loop *loop = wl_display_get_event_loop(display);
	struct wlr_backend *backend = wlr_headless_backend_create(loop);
	struct wlr_renderer *renderer = wlr_renderer_autocreate(backend);
	if (!renderer) return 1;
	wlr_renderer_init_wl_shm(renderer, display);
	wlr_linux_dmabuf_v1_create_with_renderer(display, 4, renderer);
	struct wlr_allocator *allocator = wlr_allocator_autocreate(backend, renderer);
	struct wlr_compositor *compositor = wlr_compositor_create(display, 6, renderer);
	wl_signal_add(&compositor->events.new_surface, &l_surface);
	wlr_subcompositor_create(display);
	wlr_viewporter_create(display);
	wlr_single_pixel_buffer_manager_v1_create(display);
	wlr_data_device_manager_create(display);
	wlr_presentation_create(display, backend, 2);
	tearing = wlr_tearing_control_manager_v1_create(display, 1);
	relative = wlr_relative_pointer_manager_v1_create(display);
	struct wlr_pointer_constraints_v1 *constraints = wlr_pointer_constraints_v1_create(display);
	wl_signal_add(&constraints->events.new_constraint, &l_constraint);
	struct wlr_xdg_shell *shell = wlr_xdg_shell_create(display, 5);
	wl_signal_add(&shell->events.new_toplevel, &l_toplevel);
	struct wlr_xdg_decoration_manager_v1 *deco = wlr_xdg_decoration_manager_v1_create(display);
	wl_signal_add(&deco->events.new_toplevel_decoration, &l_deco);

	seat = wlr_seat_create(display, "seat0");
	static struct wlr_keyboard keyboard;
	static const struct wlr_keyboard_impl kb_impl = { .name = "bench" };
	wlr_keyboard_init(&keyboard, &kb_impl, "bench");
	struct xkb_context *xkb = xkb_context_new(XKB_CONTEXT_NO_FLAGS);
	struct xkb_keymap *keymap = xkb_keymap_new_from_names(xkb, NULL, XKB_KEYMAP_COMPILE_NO_FLAGS);
	wlr_keyboard_set_keymap(&keyboard, keymap);
	wlr_seat_set_keyboard(seat, &keyboard);
	wlr_seat_set_capabilities(seat, WL_SEAT_CAPABILITY_POINTER | WL_SEAT_CAPABILITY_KEYBOARD);

	const char *socket = wl_display_add_socket_auto(display);
	if (!socket || !wlr_backend_start(backend)) return 1;
	output = wlr_headless_add_output(backend, width, height);
	wlr_output_init_render(output, allocator, renderer);
	struct wlr_output_state state;
	wlr_output_state_init(&state);
	wlr_output_state_set_enabled(&state, true);
	wlr_output_state_set_custom_mode(&state, width, height, (int)(hz * 1000 + 0.5));
	wlr_output_commit_state(output, &state);
	wlr_output_state_finish(&state);
	wlr_output_create_global(output, display);

	vblank_fd = timerfd_create(CLOCK_MONOTONIC, TFD_CLOEXEC);
	inject_fd = timerfd_create(CLOCK_MONOTONIC, TFD_CLOEXEC);
	wl_event_loop_add_fd(loop, vblank_fd, WL_EVENT_READABLE, on_vblank, NULL);
	wl_event_loop_add_fd(loop, inject_fd, WL_EVENT_READABLE, on_inject, NULL);
	vrr_fd = timerfd_create(CLOCK_MONOTONIC, TFD_CLOEXEC);
	wl_event_loop_add_fd(loop, vrr_fd, WL_EVENT_READABLE, on_vrr, NULL);
	start_ns = now_ns();
	grid0 = start_ns + period;
	arm(vblank_fd, grid0 - latch_lead);

	printf("SOCKET %s\n", socket);
	fflush(stdout);
	wl_display_run(display);
	fclose(logf_);
	wl_display_destroy_clients(display);
	return injected >= samples ? 0 : 1;
}
