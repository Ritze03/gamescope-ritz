// Latency-bench "game": hidden locked pointer, a scrolling striped background (GL scissored
// clears, next to free on the GPU) and the marker (marker.h). Logs "E n t1" when motion event n
// arrives and "S n t2" at the first frame presented that shows n. Times: ns, CLOCK_MONOTONIC.
// With GPU_MS, every frame first draws full-screen shader passes, their number steered by a GL
// timer query until they cost that much GPU time, and then paints over them.
// Usage: client FPS(0 = uncapped) VSYNC(0|1) LOG [GPU_MS [vk]]
// "vk": the same picture through a Vulkan swapchain (IMMEDIATE present unless VSYNC), so that it
// passes the gamescope WSI layer and asks for async flips (client_vk.h). No GPU_MS then.
#include <SDL2/SDL.h>
#include <SDL2/SDL_opengl.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "marker.h"

static uint64_t now_ns(void)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec * 1000000000ull + t.tv_nsec;
}

static FILE *out;
static int count, w, h, use_vk;

static void pump(void)
{
	SDL_Event e;
	while (SDL_PollEvent(&e)) {
		if (e.type == SDL_QUIT)
			exit(0);
		if (e.type == SDL_MOUSEMOTION && e.motion.xrel)
			fprintf(out, "E %d %llu\n", ++count, (unsigned long long)now_ns());
	}
}

#include "client_vk.h"

// x0..x1, y0..y1 as fractions from the top left.
static void rect(double x0, double y0, double x1, double y1, float r, float g, float b)
{
	if (use_vk) {
		vk_rect(x0, y0, x1, y1, r, g, b);
		return;
	}
	glScissor((int)(x0 * w), (int)((1 - y1) * h), (int)ceil((x1 - x0) * w), (int)ceil((y1 - y0) * h));
	glClearColor(r, g, b, 1);
	glClear(GL_COLOR_BUFFER_BIT);
}

// ---- GPU load ----
#define GL(type, name) static type name##_
GL(PFNGLCREATESHADERPROC, glCreateShader); GL(PFNGLSHADERSOURCEPROC, glShaderSource);
GL(PFNGLCOMPILESHADERPROC, glCompileShader); GL(PFNGLCREATEPROGRAMPROC, glCreateProgram);
GL(PFNGLATTACHSHADERPROC, glAttachShader); GL(PFNGLLINKPROGRAMPROC, glLinkProgram);
GL(PFNGLGETPROGRAMIVPROC, glGetProgramiv); GL(PFNGLUSEPROGRAMPROC, glUseProgram);
GL(PFNGLGENQUERIESPROC, glGenQueries); GL(PFNGLBEGINQUERYPROC, glBeginQuery);
GL(PFNGLENDQUERYPROC, glEndQuery); GL(PFNGLGETQUERYOBJECTIVPROC, glGetQueryObjectiv);
GL(PFNGLGETQUERYOBJECTUI64VPROC, glGetQueryObjectui64v);
#define LOAD(name) name##_ = (__typeof__(name##_))SDL_GL_GetProcAddress(#name)
#define QUERIES 8

static double load_target_ms, load_passes = 8, load_ms;

static int load_init(void)
{
	LOAD(glCreateShader); LOAD(glShaderSource); LOAD(glCompileShader); LOAD(glCreateProgram);
	LOAD(glAttachShader); LOAD(glLinkProgram); LOAD(glGetProgramiv); LOAD(glUseProgram);
	LOAD(glGenQueries); LOAD(glBeginQuery); LOAD(glEndQuery); LOAD(glGetQueryObjectiv);
	LOAD(glGetQueryObjectui64v);
	const char *src = "void main() { vec2 p = gl_FragCoord.xy * 0.001; "
	                  "for (int i = 0; i < 64; i++) p = fract(p * 1.3 + p.yx * 0.7 + 0.1); "
	                  "gl_FragColor = vec4(p, 0.0, 1.0); }";
	const GLuint s = glCreateShader_(GL_FRAGMENT_SHADER), p = glCreateProgram_();
	glShaderSource_(s, 1, &src, NULL);
	glCompileShader_(s);
	glAttachShader_(p, s);
	glLinkProgram_(p);
	GLint ok = 0;
	glGetProgramiv_(p, GL_LINK_STATUS, &ok);
	if (ok)
		glUseProgram_(p);
	return ok;
}

static void load_draw(void)
{
	static GLuint q[QUERIES];
	static double passes_of[QUERIES];
	static unsigned head, tail;
	if (!q[0])
		glGenQueries_(QUERIES, q);
	while (tail != head) {
		GLint done = 0;
		glGetQueryObjectiv_(q[tail % QUERIES], GL_QUERY_RESULT_AVAILABLE, &done);
		if (!done)
			break;
		GLuint64 ns = 0;
		glGetQueryObjectui64v_(q[tail % QUERIES], GL_QUERY_RESULT, &ns);
		load_ms = ns * 1e-6;
		// A tenth of the way per result: steady enough against another client's time slices.
		if (load_ms > 0.01)
			load_passes += 0.1 * (passes_of[tail % QUERIES] * load_target_ms / load_ms - load_passes);
		load_passes = load_passes < 1 ? 1 : load_passes > 2000 ? 2000 : load_passes;
		tail++;
	}
	const int timed = head - tail < QUERIES;
	glScissor(0, 0, w, h);
	if (timed) {
		passes_of[head % QUERIES] = (int)load_passes;
		glBeginQuery_(GL_TIME_ELAPSED, q[head % QUERIES]);
	}
	for (int i = 0; i < (int)load_passes; i++)
		glRectf(-1, -1, 1, 1);
	if (timed) {
		glEndQuery_(GL_TIME_ELAPSED);
		head++;
	}
}

int main(int argc, char **argv)
{
	const int fps = argc > 1 ? atoi(argv[1]) : 200, vsync = argc > 2 ? atoi(argv[2]) : 0;
	out = fopen(argc > 3 ? argv[3] : "client.log", "w");
	if (!out || SDL_Init(SDL_INIT_VIDEO)) {
		fprintf(stderr, "client: %s\n", SDL_GetError());
		return 1;
	}
	setvbuf(out, NULL, _IOLBF, 0);
	use_vk = argc > 5 && !strcmp(argv[5], "vk");
	SDL_Window *win = SDL_CreateWindow("latency-bench", 0, 0, 1280, 720,
		(use_vk ? SDL_WINDOW_VULKAN : SDL_WINDOW_OPENGL) | SDL_WINDOW_FULLSCREEN_DESKTOP);
	if (!win || (!use_vk && !SDL_GL_CreateContext(win))) {
		fprintf(stderr, "client: %s\n", SDL_GetError());
		return 1;
	}
	SDL_SetRelativeMouseMode(SDL_TRUE);
	SDL_ShowCursor(SDL_DISABLE);
	if (use_vk) {
		pump();
		vk_init(win, vsync);
	} else {
		SDL_GL_SetSwapInterval(vsync);
		fprintf(out, "GPU %s / %s\n", (const char *)glGetString(GL_RENDERER), SDL_GetCurrentVideoDriver());
	}
	load_target_ms = !use_vk && argc > 4 ? atof(argv[4]) : 0;
	if (load_target_ms > 0 && !load_init()) {
		fprintf(stderr, "client: the load shader did not link\n");
		return 1;
	}
	if (!use_vk)
		glEnable(GL_SCISSOR_TEST);
	const uint64_t start = now_ns();
	uint64_t next = start, mark = start;
	int shown = -1, frames = 0;
	for (;;) {
		pump();
		if (use_vk)
			vk_begin(win);
		else {
			SDL_GL_GetDrawableSize(win, &w, &h);
			glViewport(0, 0, w, h);
		}
		if (load_target_ms > 0)
			load_draw();	// painted over below (glClear ignores the bound program)
		const double off = fmod((now_ns() - start) * 0.25e-9, 0.125);
		rect(0, 0, 1, 1, 0.20f, 0.25f, 0.35f);
		for (int i = -1; i < 8; i++) {
			const double a = fmax(0, i * 0.125 + off), b = fmin(1, i * 0.125 + off + 0.05);
			if (b > a)
				rect(a, 0, b, 0.70, 0.75f, 0.55f, 0.25f);
		}
		rect(MARKER_X0 - 0.02, MARKER_Y0 - 0.02, MARKER_X1 + 0.02, MARKER_Y1 + 0.02, 0.5f, 0, 0);
		const int gray = count ^ (count >> 1);
		for (int c = 0; c < MARKER_CELLS; c++) {
			const float v = c < MARKER_BITS ? (gray >> c & 1) : c == MARKER_BITS;
			const double cw = (MARKER_X1 - MARKER_X0) / MARKER_CELLS;
			rect(MARKER_X0 + c * cw, MARKER_Y0, MARKER_X0 + (c + 1) * cw, MARKER_Y1, v, v, v);
		}
		if (count != shown) {
			shown = count;
			fprintf(out, "S %d %llu\n", shown, (unsigned long long)now_ns());
		}
		if (use_vk)
			vk_end(win);
		else
			SDL_GL_SwapWindow(win);
		frames++;
		const uint64_t now = now_ns();
		if (now - mark >= 1000000000ull) {
			if (!use_vk && start == mark)
				vk_layers_loaded();	// zink: the swapchain (and so the layer) exists by now
			fprintf(out, "FPS %.1f %dx%d relative %d\n", frames * 1e9 / (now - mark), w, h, SDL_GetRelativeMouseMode());
			if (load_target_ms > 0)
				fprintf(out, "LOAD %d %.2f\n", (int)load_passes, load_ms);
			frames = 0;
			mark = now;
		}
		if (fps > 0) {
			// Poll while waiting, so t1 is the arrival and not the next frame's start.
			// 0.37 % off the asked rate: a rate in a simple ratio to the refresh (200 on 280 Hz)
			// would keep one phase for a whole run, and runs would differ by where it happened to be.
			next += (uint64_t)(1e9 / (fps * 1.0037));
			while (now_ns() < next) {
				pump();
				nanosleep(&(struct timespec){ 0, 100000 }, NULL);
			}
			if (now_ns() > next + 100000000ull)
				next = now_ns();
		}
	}
}
