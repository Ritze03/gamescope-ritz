// Latency-bench "game": hidden locked pointer, a scrolling striped background (GL scissored
// clears, next to free on the GPU) and the marker (marker.h). Logs "E n t1" when motion event n
// arrives and "S n t2" at the first frame presented that shows n. Times: ns, CLOCK_MONOTONIC.
// Usage: client FPS(0 = uncapped) VSYNC(0|1) LOG
#include <SDL2/SDL.h>
#include <SDL2/SDL_opengl.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include "marker.h"

static uint64_t now_ns(void)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec * 1000000000ull + t.tv_nsec;
}

static FILE *out;
static int count, w, h;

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

// x0..x1, y0..y1 as fractions from the top left.
static void rect(double x0, double y0, double x1, double y1, float r, float g, float b)
{
	glScissor((int)(x0 * w), (int)((1 - y1) * h), (int)ceil((x1 - x0) * w), (int)ceil((y1 - y0) * h));
	glClearColor(r, g, b, 1);
	glClear(GL_COLOR_BUFFER_BIT);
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
	SDL_Window *win = SDL_CreateWindow("latency-bench", 0, 0, 1280, 720, SDL_WINDOW_OPENGL | SDL_WINDOW_FULLSCREEN_DESKTOP);
	if (!win || !SDL_GL_CreateContext(win)) {
		fprintf(stderr, "client: %s\n", SDL_GetError());
		return 1;
	}
	SDL_GL_SetSwapInterval(vsync);
	SDL_SetRelativeMouseMode(SDL_TRUE);
	SDL_ShowCursor(SDL_DISABLE);
	fprintf(out, "GPU %s / %s\n", (const char *)glGetString(GL_RENDERER), SDL_GetCurrentVideoDriver());
	glEnable(GL_SCISSOR_TEST);
	const uint64_t start = now_ns();
	uint64_t next = start, mark = start;
	int shown = -1, frames = 0;
	for (;;) {
		pump();
		SDL_GL_GetDrawableSize(win, &w, &h);
		glViewport(0, 0, w, h);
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
		SDL_GL_SwapWindow(win);
		frames++;
		const uint64_t now = now_ns();
		if (now - mark >= 1000000000ull) {
			fprintf(out, "FPS %.1f %dx%d relative %d\n", frames * 1e9 / (now - mark), w, h, SDL_GetRelativeMouseMode());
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
