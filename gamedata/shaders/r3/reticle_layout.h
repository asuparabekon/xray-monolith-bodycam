// The reticle atlas layout, shared by the C++ builder and reader and the HLSL decoder. Every byte is described in
// reticle_vector.h. Offsets are bytes.
#ifndef RETICLE_LAYOUT_H
#define RETICLE_LAYOUT_H
#define RETICLE_FORMAT_VERSION 14
#define RETICLE_HEADER_VERSION 7
#define RETICLE_HEADER_FLAGS 10
#define RETICLE_STREAM_WIDTH 128 // descriptor stream texels per row, from row 1
#define RETICLE_GRID 32 // grid cells across the drawing each way
#define RETICLE_PIECE_TEXELS 6
#define RETICLE_CURVE_TEXELS 3

#define RETICLE_ROLE_ILLUM 1
#define RETICLE_ROLE_COLOUR 2
#define RETICLE_ROLE_FIBRE 3

#define RETICLE_FLAG_ILLUMINATES 1
#define RETICLE_FLAG_PAINT 2
#define RETICLE_FLAG_HOLO 4
#define RETICLE_FLAG_FFP_PARTS 8 // parts in the sight's own focal plane
#define RETICLE_FLAG_SFP_PARTS 16 // parts that keep their size (second focal plane)
#define RETICLE_FLAG_DIAL_PARTS 32 // parts that keep their size and turn with the zoom (a magnification dial)
#define RETICLE_FLAG_FIBRE 64

// the settings record at the start of the descriptor stream
#define RETICLE_RECORD_BYTES 36
#define RETICLE_RECORD_RADIUS 0
#define RETICLE_RECORD_MARK_COUNT 2
#define RETICLE_RECORD_DRAWING_COLOURS 3
#define RETICLE_RECORD_LUMINANCE 4
#define RETICLE_RECORD_GLOW_STRENGTH 6
#define RETICLE_RECORD_GLOW_SIZE 7
#define RETICLE_RECORD_FIBRE_STRENGTH 8
#define RETICLE_RECORD_FIBRE_GLOW_STRENGTH 9
#define RETICLE_RECORD_FIBRE_GLOW_SIZE 10
#define RETICLE_RECORD_STEP_COUNT 11
#define RETICLE_RECORD_STEPS 12
#define RETICLE_RECORD_HOLO_SOFTNESS 20
#define RETICLE_RECORD_HOLO_LEVEL 21
#define RETICLE_RECORD_GHOST_LEVEL 22
#define RETICLE_RECORD_GRAIN_DEPTH 23
#define RETICLE_RECORD_GHOST_X 24
#define RETICLE_RECORD_GHOST_Y 26
#define RETICLE_RECORD_GRAIN_SIZE 28
#define RETICLE_RECORD_GRAIN_SHIFT 30
#define RETICLE_RECORD_GRAIN_RATE 32

#define RETICLE_GLOW_MAX_RADIUS 48 // glow taps per axis; the C++ reach mask reads it too
#endif
