// Reticle atlases: the self-describing texture a 3DSS reticle is drawn from, at the path of the bitmap it
// replaces and on the same square. Settings, Mark Switch marks, illumination and emission, for 3DSS scope and
// reflex reticles (layout in reticle_layout.h, every byte in reticle_vector.h). The only writer is the engine's
// src/Layers/xrRender/reticle_vector (in game from SVG, or its command-line tool). An atlas of another format is
// recognised and not drawn (magenta with r__reticle_debug). Evaluation only; every path composes the result its
// own way.
#ifndef RETICLE_ATLAS_H
#define RETICLE_ATLAS_H

#include "reticle_layout.h"

#ifndef RETICLE_ATLAS_PARAMS_DECLARED
#define RETICLE_ATLAS_PARAMS_DECLARED
// engine settings: x holographic level, y brightness, z holographic grain depth, w line weight (0 realistic .. 1 bold)
uniform float4 reticle_atlas_params;
// x: the glow targets are bound (reticle_atlas_core_out / glow_out), y: invalid-atlas debug, z: global edge
// softness
uniform float4 reticle_atlas_control;
// x 1 = the glow targets are bound at slots 2 and 3 for this reflex draw, -1 = a renderer extension draws this
// reflex again later (a PiP capture): no reticle light now; y 1 = $user$reticle_image_emission / _glow hold the
// frame's reflex glow for the lenses
uniform float4 reticle_atlas_reflex_glow;
#endif

// Global pixel-footprint control, independent of magnification and authored shape size (r__reticle_softness).
float reticle_edge_softness()
{
	return reticle_atlas_control.z;
}

struct ReticleAtlas
{
	bool recognised; // an atlas header is present: never treat the texture as a legacy bitmap
	bool valid;      // an atlas of this format that passed every check
	uint piece_count;
	uint curve_count;
	uint list_entries; // u16 entries in the grid's piece lists
	uint flags;
	uint mark_count;    // Mark Switch marks (patterns) the atlas draws, at least 1
	bool drawing_colours; // the illumination takes the drawing's colours, not the sight's Mark Switch colour
	bool illumination_on; // selected Mark Switch state; independent of fibre
	float luminance;     // lit core at the top brightness step, scene luminance
	float fibre;         // fibre emission per unit of sky luminance
	uint step_count;     // authored brightness steps (0 = the Mark Switch colour's magnitude)
	uint2 steps;         // brightness * 255 of each Mark Switch mark from the first, four bytes per component
	float coord_scale;   // half-squares per coordinate step
	uint2 mask_size;     // holographic mask texels, 0 = no mask
	uint mask_row;
	float mask_mean;
	// a hologram's look (applied by the reflex shader): edge softness, level against an LED reticle, ghost level and offset
	float holo_softness, holo_level, holo_ghost_level;
	float2 holo_ghost_offset;
	// its grain mask (reticle_vector_grain): depth, half-squares per repeat, shift per mm of eye movement, changes per
	// second
	float grain_depth, grain_size, grain_shift, grain_rate;
};

// Where a pixel is on the reticle, per focal plane: its place on the reticle texture (-1 .. 1, x right, y down) for
// the parts that grow with the zoom (ffp) and for those that keep their size (sfp), and their change per screen
// pixel. The dial parts sit at the sfp place turned by dial_angle (radians).
struct ReticleView
{
	float2 ffp, ffp_dx, ffp_dy;
	float2 sfp, sfp_dx, sfp_dy;
	float dial_angle;
};

struct ReticleMarks
{
	float illum;      // coverage of the illuminated elements
	float3 illum_rgb; // illumination colour times coverage (white with the sight's colours)
	float paint;      // colour-layer coverage after same-name illumination replacement
	float3 paint_rgb; // painted albedo, coverage weighted
	float fibre;     // coverage of ambient-powered elements
	float3 fibre_rgb; // ambient-powered emission, independent of illumination
};

uint4 ratlas_texel(Texture2D t, uint x, uint y)
{
	return uint4(round(t.Load(int3(x, y, 0)) * 255.0));
}

// descriptor stream texel k: (k % 128, 1 + k / 128)
uint4 ratlas_stream(Texture2D t, uint k)
{
	return ratlas_texel(t, k % RETICLE_STREAM_WIDTH, 1 + k / RETICLE_STREAM_WIDTH);
}

#define RATLAS_RECORD_TEXELS (RETICLE_RECORD_BYTES / 4) // the settings record at the start of the descriptor stream

// byte i of the settings record, from its texels as reticle_vector_open loaded them
uint ratlas_record_byte(uint4 rec[RATLAS_RECORD_TEXELS], uint i)
{
	const uint4 v = rec[i >> 2];
	const uint c = i & 3;
	return c == 0 ? v.x : (c == 1 ? v.y : (c == 2 ? v.z : v.w));
}

uint ratlas_record_u16(uint4 rec[RATLAS_RECORD_TEXELS], uint i)
{
	return ratlas_record_byte(rec, i) | (ratlas_record_byte(rec, i + 1) << 8);
}

float ratlas_record_s16(uint4 rec[RATLAS_RECORD_TEXELS], uint i)
{
	const uint v = ratlas_record_u16(rec, i);
	return v >= 32768 ? float(v) - 65536.0 : float(v);
}

// Holographic sights widen the filter footprint by this much (the reflex shader sets it)
static float ratlas_soften = 1.0;

float reticle_atlas_line_weight()
{
	return reticle_atlas_params.w;
}

// The settings record (reticle_layout.h): grid size, marks, colours, illumination, brightness steps, hologram and
// grain
void ratlas_read_record(uint4 rec[RATLAS_RECORD_TEXELS], inout ReticleAtlas a)
{
	a.coord_scale = ratlas_record_u16(rec, RETICLE_RECORD_RADIUS) / 32767.0 / 32767.0;
	a.mark_count = ratlas_record_byte(rec, RETICLE_RECORD_MARK_COUNT);
	a.drawing_colours = ratlas_record_byte(rec, RETICLE_RECORD_DRAWING_COLOURS) == 1;
	const uint luminance = ratlas_record_u16(rec, RETICLE_RECORD_LUMINANCE);
	a.luminance = luminance / 512.0;
	a.step_count = min(ratlas_record_byte(rec, RETICLE_RECORD_STEP_COUNT), 8u);
	a.steps = uint2(ratlas_record_u16(rec, RETICLE_RECORD_STEPS) | ratlas_record_u16(rec, RETICLE_RECORD_STEPS + 2) << 16,
		ratlas_record_u16(rec, RETICLE_RECORD_STEPS + 4) | ratlas_record_u16(rec, RETICLE_RECORD_STEPS + 6) << 16);
	a.holo_softness = max(ratlas_record_byte(rec, RETICLE_RECORD_HOLO_SOFTNESS) / 32.0, 1.0);
	a.holo_level = ratlas_record_byte(rec, RETICLE_RECORD_HOLO_LEVEL) / 100.0;
	a.holo_ghost_level = ratlas_record_byte(rec, RETICLE_RECORD_GHOST_LEVEL) / 255.0;
	a.holo_ghost_offset = float2(ratlas_record_s16(rec, RETICLE_RECORD_GHOST_X), ratlas_record_s16(rec, RETICLE_RECORD_GHOST_Y)) / 32767.0;
	a.grain_depth = ratlas_record_byte(rec, RETICLE_RECORD_GRAIN_DEPTH) / 255.0;
	a.grain_size = max(ratlas_record_u16(rec, RETICLE_RECORD_GRAIN_SIZE) / 4096.0, 1.0 / 4096.0);
	a.grain_shift = ratlas_record_u16(rec, RETICLE_RECORD_GRAIN_SHIFT) / 65535.0;
	a.grain_rate = ratlas_record_byte(rec, RETICLE_RECORD_GRAIN_RATE) / 16.0;
	a.fibre = ratlas_record_byte(rec, RETICLE_RECORD_FIBRE_STRENGTH) / 32.0;
}

// The 3DSS Mark Switch colours are made for blending a bitmap; emitted as light they read pale, so the lit hue
// is saturated by raising each channel, relative to the brightest, to this power
#define RATLAS_HUE_SATURATION 3.0

float3 ratlas_hue(float3 colour)
{
	const float peak = max(colour.r, max(colour.g, colour.b));
	return peak > 0.0 ? pow(colour / peak, RATLAS_HUE_SATURATION) : float3(0, 0, 0);
}

#include "reticle_vector.h"

ReticleAtlas reticle_atlas_open(Texture2D t)
{
	ReticleAtlas a = (ReticleAtlas)0;
	uint w, h, levels;
	t.GetDimensions(0, w, h, levels);
	if (w < 8 || h < 8)
		return a;
	const uint4 t0 = ratlas_texel(t, 0, 0), t1 = ratlas_texel(t, 1, 0);
	if (all(t0 == uint4(0x52, 0x45, 0x54, 0x49)) && all(t1.xyz == uint3(0x43, 0x4C, 0x45))) // "RETICLE"
	{
		a.recognised = true;
		if (t1.w == RETICLE_FORMAT_VERSION)
			a = reticle_vector_open(t, a, w, h);
	}
	return a;
}


// The angle of a magnification dial, as 3DSS turns the dial of its 1P59 bitmap: `fraction` 0 at the sight's lowest
// magnification, 1 at its highest (each 3DSS path computes it its own way)
float reticle_dial_angle(float fraction)
{
	const float shift = 0.053; // the dial's offset at the lowest magnification
	return -3.14159265 * (fraction + shift) / (1.0 + shift);
}

// The dial's turn at `zoom_fraction` (0 at the sight's lowest magnification, 1 at its highest, linear in
// magnification), from the 1P59 glyph angles measured at 3x, 4x .. 10x. shortcut: the 1P59 calibration serves
// every dial, until the settings record carries per-optic dial data (reticle builder, reserved record bytes).
float reticle_dial_fraction(float zoom_fraction)
{
	const float fractions[8] = {0.0000, 0.2032, 0.3907, 0.5557, 0.6956, 0.8155, 0.9151, 1.0000};
	const float mag = 3.0 + 7.0 * saturate(zoom_fraction);
	// ceil: a whole magnification ends its segment (t = 1), as the table's original search picked it
	const int i = clamp(int(ceil(mag - 3.0)) - 1, 0, 6);
	return lerp(fractions[i], fractions[i + 1], mag - (3.0 + i));
}

// The view at `ffp` and `sfp` (ReticleView), with their screen derivatives: call it in uniform control flow
ReticleView reticle_atlas_view(float2 ffp, float2 sfp, float dial_angle)
{
	ReticleView v;
	v.ffp = ffp;
	v.sfp = sfp;
	v.ffp_dx = ddx(ffp);
	v.ffp_dy = ddy(ffp);
	v.sfp_dx = ddx(sfp);
	v.sfp_dy = ddy(sfp);
	v.dial_angle = dial_angle;
	return v;
}

// The view moved by `offset` half-squares in both planes (a hologram's ghost image)
ReticleView reticle_atlas_view_shift(ReticleView v, float2 offset)
{
	v.ffp += offset;
	v.sfp += offset;
	return v;
}

// All marks of Mark Switch mark `current` (markswitch_current, 0 based) at the view's place
ReticleMarks reticle_atlas_marks(Texture2D t, ReticleAtlas a, ReticleView v, float current, float illumination)
{
	a.illumination_on = illumination > 0.0;
	a.drawing_colours = a.drawing_colours || markswitch_current.y < 0.5;
	return reticle_vector_marks(t, a, v, current);
}

// The brightness of Mark Switch mark `current`: the atlas's authored step for this mark, else `fallback`
float ratlas_level(ReticleAtlas a, float current, float fallback)
{
	if (a.step_count == 0)
		return fallback;
	const uint i = min(uint(max(current, 0.0)), a.step_count - 1);
	return ((i < 4 ? a.steps.x : a.steps.y) >> (8 * (i & 3)) & 255) / 255.0;
}

// The illumination of Mark Switch mark `current`. x,y,z = hue at full value, w = brightness 0..1 (0 = off).
// With the sight's colours: the hue of the Mark Switch colour (markswitch_color.rgb, black = off; its alpha
// carries the dot offset), at the authored step or else the colour's magnitude. With the drawing's colours each
// lit shape brings its own colour (ReticleMarks.illum_rgb), so the hue here is white.
// Fibre is independent; missing Mark Switch colour definitions use the drawing.
float4 reticle_atlas_lighting(ReticleAtlas a, float4 colour, float current)
{
	const bool has_colour = markswitch_current.y > 0.5;
	const float peak = max(colour.r, max(colour.g, colour.b));
	if (has_colour && peak <= 0.0) return 0.0;
	if (a.drawing_colours || !has_colour)
		return float4(1, 1, 1, ratlas_level(a, current, 1.0));
	return float4(ratlas_hue(colour.rgb), ratlas_level(a, current, saturate(peak)));
}

// The luminance of the sky light falling on an upward face, from the weather's ambient, sky and sun colours: what
// a fibre gathers
float ratlas_sky_luminance()
{
	const float3 light = max(L_ambient.rgb, 0.0) + max(L_hemi_color.rgb, 0.0) + max(L_sun_color.rgb, 0.0);
	return dot(light, float3(0.299, 0.587, 0.114));
}

// The two parts of an emission, kept apart for their own glow, and the coverage of each (x illumination, y fibre).
struct ReticleEmission
{
	float3 illum, fibre;
	float2 coverage;
};

// The lit core in scene luminance, unbounded and premultiplied by coverage. The engine scales it by the eye's
// exposure, spreads its glow and shoulders it toward white (reticle_emission_combine.ps). parts goes with the
// (scaled) result to reticle_atlas_inline, or to reticle_atlas_core_out / glow_out.
float3 reticle_atlas_emission(ReticleAtlas a, ReticleMarks m, float4 illumination, out ReticleEmission parts)
{
	const float brightness = reticle_atlas_params.y;
	parts.coverage = saturate(float2(m.illum, m.fibre));
	parts.illum = brightness * illumination.rgb * m.illum_rgb * illumination.w * a.luminance;
	parts.fibre = brightness * m.fibre_rgb * a.fibre * ratlas_sky_luminance();
	return parts.illum + parts.fibre;
}

// Light added straight into the scene when the glow targets are not bound: no glow, the hue kept by a soft clip
float3 reticle_atlas_inline(ReticleEmission parts, float3 emission)
{
	const float peak = max(emission.r, max(emission.g, emission.b));
	const float coverage = max(any(parts.illum > 0.0) ? parts.coverage.x : 0.0,
		any(parts.fibre > 0.0) ? parts.coverage.y : 0.0);
	// average over the covered area, not the pixel, so a barely covered bright pixel stays dim
	const float level = (1.0 - exp(-peak / max(coverage, 1e-6))) * coverage;
	return peak > 0.0 ? emission * (level / peak) : 0.0;
}

// The glow targets' outputs: illumination (slot 2) and fibre (slot 3) kept apart for their own glow. RGB is
// coverage-weighted radiance, alpha the coverage; the engine blends them premultiplied, not with the material's blend.
float4 reticle_atlas_core_out(ReticleEmission parts, float3 emission)
{
	const float3 total = parts.illum + parts.fibre;
	return float4(emission * parts.illum / max(total, 1e-20), any(emission > 0.0) && any(parts.illum > 0.0) ? parts.coverage.x : 0.0);
}

float4 reticle_atlas_glow_out(ReticleEmission parts, float3 emission)
{
	const float3 total = parts.illum + parts.fibre;
	return float4(emission * parts.fibre / max(total, 1e-20), any(emission > 0.0) && any(parts.fibre > 0.0) ? parts.coverage.y : 0.0);
}

// Reflective paint: albedo times the luminance of the light behind the reticle, never emissive.
float3 reticle_atlas_paint(ReticleMarks m, float background_luminance)
{
	return m.paint > 0.0 ? m.paint_rgb / m.paint * background_luminance : 0.0;
}

bool reticle_atlas_emission_external()
{
	return reticle_atlas_control.x > 0.5;
}

#endif
