#pragma once

// Pure gain calculation for every Steam Audio voice branch (2D dry/body, 3D direct, diffracted path,
// per-emitter traced reflections, listener room reverb, and emitter priority).
//
// Keeping all branch gains in one unit-tested function ensures:
//   - Every branch carries its final linear scale (including direct_gain, pathing_gain, reflections_gain,
//     gunfire_gain, body_send, indoor_room) so mixer, room bus, and trace columns share one unit system.
//   - Traced reflections (`own_refl`) take the level at the listener (`level * loud * reflections_gain`),
//     never multiplying by `min_distance` or undoing full `1/inverse` (which over-corrects inside rooms
//     where Steam Audio's diffuse IR drops only ~5 dB over 1..10 m).
//   - Diffracted paths arriving through doorways (`path_room_send`) excite the listener's room reverb
//     at the same `body_send` calibration as the player's own sounds, so other-room voices get both
//     their own room's reflections and the listener's room reverb indoors while staying dry outdoors.
#include <algorithm>
#include <cmath>

namespace SteamAudioGains
{
constexpr float kMinDistanceEps = 1e-3f; // matches engine EPS_L
// Steam Audio's zeroth-order spherical harmonic Y_0^0 = 1 / sqrt(4 * pi) (spherical_harmonics.cc).
// Undo it when feeding the omni path channel (path_out[0]) into the mono listener room reverb bus.
constexpr float kInvY00 = 3.5449077f;

struct GainConfig
{
	float direct_gain = 1.f;
	float pathing_gain = 1.f;
	float reflections_gain = 1.f;
	float gunfire_gain = 1.f;
	float body_send = 0.5f;
	float indoor_room = 1.f;
	bool keep_tails = true;
};

struct FlatInput
{
	float smooth_volume = 0.f;
	float listener_indoor = 0.f;
	bool is_body = false;
	bool loud = false;
	bool tail = false;
};

struct WorldInput
{
	float dist = 0.f;
	float min_distance = 1.f;
	float max_distance = 100.f;
	float source_volume = 1.f;
	float base_volume = 1.f;
	float mixer_volume = 1.f;
	float fade_volume = 1.f;
	float rolloff = 1.f;
	bool loud = false;
	bool distant = false;
};

struct VoiceGains
{
	float direct = 0.f; // 2D dry or 3D direct HRTF (already scaled by direct_gain for 3D)
	float path = 0.f; // Ambisonic diffracted path (before (1 - occlusion) * path_mix)
	float path_level = 0.f; // heard path level without * dist (for quiet-voice culling)
	float own_refl = 0.f; // per-emitter traced reflections (before own_mix)
	float room_send = 0.f; // listener room reverb bus (before (1 - own_mix) for 3D)
	float path_room_send = 0.f; // diffracted path_out[0] into listener room reverb (when own_mix == 1, includes 1/Y_0^0)
	float path_room_fallback = 0.f; // diffracted path_out[0] into listener room reverb (when own_mix == 0, includes 1/Y_0^0)
	float priority = 0.f; // heard level with loudness: ranks emitter assignment, retirement, and re-trace order
};

inline VoiceGains ComputeFlat(const FlatInput& in, const GainConfig& cfg)
{
	VoiceGains out{};
	const float vol = std::max(in.smooth_volume, 0.f);
	out.direct = vol;
	if (!in.is_body)
		return out;
	const float loud = in.loud ? std::max(cfg.gunfire_gain, 0.f) : 1.f;
	float send = std::max(cfg.body_send, 0.f) * loud;
	// Indoors the packs' take is a short slap under the shot, so the shot itself also fills the room;
	// recorded tail layers never feed the room reverb.
	if (in.loud && cfg.keep_tails)
		send *= in.tail ? 0.f : std::max(cfg.indoor_room, 0.f) * std::clamp(in.listener_indoor, 0.f, 1.f);
	out.room_send = vol * send * std::max(cfg.reflections_gain, 0.f);
	return out;
}

inline VoiceGains ComputeWorld(const WorldInput& in, const GainConfig& cfg)
{
	VoiceGains out{};
	const float dist = std::max(in.dist, 0.f);
	// Stock X-Ray attenuation: linear fade over min..max distance (SoundRender_Emitter_FSM.cpp)
	// plus OpenAL's INVERSE_DISTANCE_CLAMPED with reference = min_distance and rolloff = psSoundRolloff.
	const float range = in.max_distance - in.min_distance;
	float attenuation = range > 0.f ? (in.max_distance - dist) / range : 1.f;
	attenuation = std::clamp(attenuation, 0.f, std::max(in.source_volume, 0.f));

	const float reference = std::max(in.min_distance, kMinDistanceEps);
	const float clamped = std::clamp(dist, reference, std::max(in.max_distance, reference));
	const float rolloff = std::max(in.rolloff, 0.f);
	const float inverse = reference / (reference + rolloff * (clamped - reference));

	const float raw = std::max(in.base_volume * in.mixer_volume * attenuation * in.fade_volume, 0.f);
	const float level = std::min(raw, 1.f) * inverse;
	const float loud = in.loud ? std::max(cfg.gunfire_gain, 0.f) : 1.f;
	const float refl_gain = std::max(cfg.reflections_gain, 0.f);

	out.direct = level * std::max(cfg.direct_gain, 0.f);
	// Pathing carries Steam Audio's 1/path_length: undo at the direct distance so a path as long as
	// the direct line plays at the direct sound's level. path_level keeps the heard level (without * dist)
	// so the quiet-voice shortcut does not get defeated by far-away occluded sounds.
	const float path_gain = std::max(cfg.pathing_gain, 0.f);
	out.path_level = level * path_gain;
	out.path = out.path_level * std::max(dist, 1.f);
	out.priority = level * loud;
	if (in.distant)
		return out;

	// Reflections take the level at the listener, matching stock (tests/live/steam_audio_mix.lua) and
	// the player's own sounds: inside a room Steam Audio's diffuse IR drops slowly (~5 dB over 1..10 m),
	// so scaling by distance or min_distance over-boosts same-room voices and outdoor/occluded gunfire.
	out.own_refl = level * loud * refl_gain;
	// Room reverb is traced at the listener (no source-distance loss), so it takes the level at the listener.
	out.room_send = level * loud * refl_gain;
	// An occluded voice arriving through a doorway (path_out[0], scaled by Y_0^0) enters the listener's
	// room and excites the listener's room reverb at the same body_send calibration as the player's own
	// sounds (or full loud * refl_gain when falling back without an emitter).
	out.path_room_send = std::max(cfg.body_send, 0.f) * loud * refl_gain * kInvY00;
	out.path_room_fallback = loud * refl_gain * kInvY00;
	return out;
}
} // namespace SteamAudioGains
