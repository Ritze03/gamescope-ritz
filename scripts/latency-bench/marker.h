// The marker the client draws and the host reads: a row of cells near the bottom of the picture,
// MARKER_BITS Gray-coded bits of "motion events received", then a white and a black reference
// cell. Positions are fractions of the picture, so scaling does not move them.
#define MARKER_BITS 12
#define MARKER_CELLS (MARKER_BITS + 2)
#define MARKER_X0 0.22
#define MARKER_X1 0.78
#define MARKER_Y0 0.73
#define MARKER_Y1 0.81
#define MARKER_SAMPLE_Y 0.77
