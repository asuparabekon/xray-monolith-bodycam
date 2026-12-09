#include "stdafx.h"

#include "svp_reference_optics.h"
#include "svp_gameplay_cvars.h"
#include "svp_optic_fields.h"
namespace
{
xrCriticalSection referenceOpticsLock;
SvpReferenceOpticsFrame referenceOptics;
}

bool svp_reference_optics_read(SvpReferenceOpticsFrame& output)
{
	xrCriticalSectionGuard lock(&referenceOpticsLock);
	output = referenceOptics;
	return output.enabled;
}

bool svp_reference_optics_publish(const SvpReferenceOpticsFrame& input)
{
	xrCriticalSectionGuard lock(&referenceOpticsLock);
	if (referenceOptics.enabled && referenceOptics.frame == input.frame && referenceOptics.session == input.session)
		return false;
	referenceOptics = input;
	return true;
}

void svp_reference_optics_clear()
{
	xrCriticalSectionGuard lock(&referenceOpticsLock);
	referenceOptics = {};
}

void CSecondVPParams::PublishWeaponPose(const WeaponPoseSnapshot& pose)
{
	xrCriticalSectionGuard guard(m_snapshot_lock);
	m_weapon_pose = pose;
}

bool CSecondVPParams::ReadWeaponPose(WeaponPoseSnapshot& pose) const
{
	xrCriticalSectionGuard guard(m_snapshot_lock);
	pose = m_weapon_pose;
	return pose.frame != u32(-1);
}

void CSecondVPParams::ClearWeaponPose()
{
	xrCriticalSectionGuard guard(m_snapshot_lock);
	m_weapon_pose = WeaponPoseSnapshot{};
}

void CSecondVPParams::PublishSight(const SightSnapshot& sight)
{
	xrCriticalSectionGuard guard(m_snapshot_lock);
	m_sight = sight;
}

bool CSecondVPParams::ReadSight(SightSnapshot& sight) const
{
	xrCriticalSectionGuard guard(m_snapshot_lock);
	sight = m_sight;
	return sight.frame != u32(-1);
}

void CSecondVPParams::ClearSight()
{
	xrCriticalSectionGuard guard(m_snapshot_lock);
	m_sight = SightSnapshot{};
}

void CSecondVPParams::AppendFireTrace(const FireTrace& trace)
{
	xrCriticalSectionGuard guard(m_snapshot_lock);
	m_fire_traces[m_fire_trace_head % 16] = trace;
	++m_fire_trace_head;
}

void CSecondVPParams::ReadFireTraces(FireTrace (&traces)[16]) const
{
	xrCriticalSectionGuard guard(m_snapshot_lock);
	for (u32 i = 0; i < 16; ++i)
		traces[i] = m_fire_traces[i];
}

namespace
{
using namespace svp_optic_schema;

constexpr SObjectMemberDescriptor s_objective_members[] = { { "x", true, true, -8.0, 64.0, false, false },
	{ "y", true, true, -8.0, 64.0, false, false }, { "z", true, true, 0.0, 64.0, true, false },
	{ "radius", true, true, 0.0, 64.0, true, false } };

constexpr SObjectMemberDescriptor s_lane_members[] = { { "x", true, false, 0.0, 0.0, false, false },
	{ "y", true, false, 0.0, 0.0, false, false }, { "z", true, false, 0.0, 0.0, false, false },
	{ "w", true, false, 0.0, 0.0, false, false } };

constexpr LPCSTR s_magnification_modes[] = { "fixed", "continuous", "detent" };

#define SVP_INT(id, name, req, reg, src, low, high) \
	{ id, name, type_integer, req, reg, src, low, high, 0, 0, 0, true, false, false, false, false, false, nullptr, 0, nullptr, 0, nullptr, \
		false, 0, "" }
#define SVP_NUM(id, name, req, reg, src, low, high, zero, exclusive, rule) \
	{ id, name, type_number, req, reg, src, low, high, 0, 0, 0, true, false, zero, exclusive, false, false, nullptr, 0, nullptr, 0, \
		nullptr, false, 0, rule }
#define SVP_BOOL(id, name, req, reg, src) \
	{ id, name, type_boolean, req, reg, src, 0, 0, 0, 0, 0, false, false, false, false, false, false, nullptr, 0, nullptr, 0, nullptr, \
		false, 0, "" }
#define SVP_STR(id, name, req, cap) \
	{ id, name, type_string, req, false, false, 0, 0, cap, 0, 0, false, false, false, false, false, true, nullptr, 0, nullptr, 0, nullptr, \
		false, 0, "" }
#define SVP_OBJECT(id, name, req, reg, src, fields) \
	{ id, name, type_objective, req, reg, src, 0, 0, 0, 0, 0, true, false, false, false, false, false, fields, _countof(fields), nullptr, \
		0, nullptr, false, 0, "" }
#define SVP_LANE(id, name, req, reg, src, fields) \
	{ id, name, type_lane, req, reg, src, 0, 0, 0, 0, 0, true, false, false, false, false, false, fields, _countof(fields), nullptr, 0, \
		nullptr, false, 0, "" }
#define SVP_ENUM(id, name, req, reg, src, values, rule) \
	{ id, name, type_mode, req, reg, src, 0, 0, 0, 0, 0, false, false, false, false, false, false, nullptr, 0, values, _countof(values), \
		nullptr, false, 0, rule }
#define SVP_ARRAY(id, name, req, reg, src, amin, amax, low, high, rule) \
	{ id, name, type_magnifications, req, reg, src, low, high, 0, amin, amax, true, true, false, true, false, false, nullptr, 0, nullptr, \
		0, "number", false, 0, rule }
#define SVP_MAP(id, name, req, value_type, value_non_empty, value_capacity, rule) \
	{ id, name, type_sources, req, false, false, 0, 0, 0, 0, 0, false, false, false, false, false, false, nullptr, 0, nullptr, 0, \
		value_type, value_non_empty, value_capacity, rule }

constexpr SFieldDescriptor s_optic_fields[] = { SVP_INT(field_context_token, "context_token", true, false, false, 1, u32(-1)),
	SVP_STR(field_context, "context", true, sizeof(string256)), SVP_STR(field_weapon, "weapon", true, sizeof(string128)),
	SVP_INT(field_weapon_id, "weapon_id", true, false, false, 0, u16(-1)), SVP_STR(field_scope, "scope", false, sizeof(string128)),
	SVP_STR(field_diagnostic_scope, "diagnostic_scope", false, sizeof(string128)),
	SVP_STR(field_identity_source, "identity_source", true, sizeof(string64)),
	SVP_INT(field_zoom_type, "zoom_type", true, false, false, 0, u8(-1)), SVP_STR(field_profile_id, "profile_id", true, sizeof(string128)),
	SVP_STR(field_spec_section, "spec_section", false, sizeof(string128)), SVP_STR(field_model, "model", false, sizeof(string32)),
	SVP_STR(field_binding, "binding", false, sizeof(string32)), SVP_STR(field_binding_section, "binding_section", false, sizeof(string128)),
	SVP_INT(field_reticle_type, "reticle_type", true, true, true, 0, u8(-1)),
	SVP_BOOL(field_hybrid_reflex, "hybrid_reflex", false, true, true),
	SVP_OBJECT(field_objective_offset, "objective_offset", false, true, true, s_objective_members),
	SVP_NUM(field_objective_mm, "objective_mm", false, true, true, 0, 200, false, true, ""),
	SVP_NUM(field_middle_grey, "middle_grey", true, true, true, 0, 2, true, false, ""),
	SVP_NUM(field_adapt_speed, "adapt_speed", true, true, true, 0, 20, true, false, ""),
	SVP_NUM(field_convergence_limit_m, "convergence_limit_m", true, true, true, 2, 1000, true, false, ""),
	SVP_NUM(field_tunneling_parallax, "tunneling_parallax", true, true, true, 0, 0.15, true, false, ""),
	SVP_NUM(field_tunneling_min, "tunneling_min", true, true, true, 0, 1, true, false, "paired_order:tunneling_max"),
	SVP_NUM(field_tunneling_max, "tunneling_max", true, true, true, 0, 1, true, false, "paired_order:tunneling_min"),
	SVP_NUM(field_tunneling_softness, "tunneling_softness", true, true, true, 0, 0.1, true, false, ""),
	SVP_NUM(field_tracking_speed, "tracking_speed", true, true, true, 0.1, 30, false, false, ""),
	SVP_NUM(field_tracking_accel, "tracking_accel_mm_s2", true, true, true, 1, 500, false, false, ""),
	SVP_NUM(field_tracking_limit, "tracking_limit_mm", true, true, true, 0, 20, true, false, ""),
	SVP_NUM(field_eye_relief_low, "eye_relief_low_mm", true, true, true, 20, 150, false, false, ""),
	SVP_NUM(field_eye_relief_high, "eye_relief_high_mm", true, true, true, 20, 150, false, false, ""),
	SVP_NUM(field_exit_pupil_low, "exit_pupil_low_mm", true, true, true, 0, 100, true, false, ""),
	SVP_NUM(field_exit_pupil_high, "exit_pupil_high_mm", true, true, true, 0, 100, true, false, ""),
	SVP_NUM(field_pupil_parity, "pupil_parity", true, true, true, -1, 1, true, false, ""),
	SVP_NUM(field_pupil_field_low, "pupil_field_low", true, true, true, 0, 6, true, false, ""),
	SVP_NUM(field_pupil_field_high, "pupil_field_high", true, true, true, 0, 6, true, false, ""),
	SVP_NUM(field_transmission, "transmission", true, true, true, 0, 1, true, false, ""),
	SVP_NUM(field_twilight_strength, "twilight_strength", true, true, true, 0, 1, true, false, ""),
	SVP_NUM(field_glass_tint_r, "glass_tint_r", false, true, true, 0, 1, true, false, ""),
	SVP_NUM(field_glass_tint_g, "glass_tint_g", false, true, true, 0, 1, true, false, ""),
	SVP_NUM(field_glass_tint_b, "glass_tint_b", false, true, true, 0, 1, true, false, ""),
	SVP_NUM(field_glass_tint_strength, "glass_tint_strength", false, true, true, 0, 1, true, false, ""),
	SVP_INT(field_lens_coating, "lens_coating", false, true, true, 0, 2),
	SVP_NUM(field_apparent_field_tangent, "apparent_field_tangent", false, true, true, .001, 4, false, false, ""),
	SVP_NUM(field_bitmap_field_tangent, "bitmap_field_tangent", false, true, true, .001, 4, false, false, ""),
	SVP_NUM(field_physical_min, "physical_min", false, true, true, 0, 200, false, true, "optional_pair_order:physical_max"),
	SVP_NUM(field_physical_max, "physical_max", false, true, true, 0, 200, false, true, "optional_pair_order:physical_min"),
	SVP_BOOL(field_eye_coupling, "eye_coupling", true, true, true),
	SVP_NUM(field_reticle_illum, "reticle_illum", true, true, true, 0, 1, true, false, ""),
	SVP_ENUM(field_magnification_mode, "magnification_mode", false, true, true, s_magnification_modes,
		"optional_pair_mode_length:magnifications"),
	SVP_ARRAY(
		field_magnifications, "magnifications", false, true, true, 1, 16, 0, SVP_MAG_LIMIT, "optional_pair_mode_length:magnification_mode"),
	SVP_LANE(field_mod_lane, "mod_lane", false, true, true, s_lane_members),
	SVP_MAP(field_sources, "sources", true, "string", true, sizeof(string256), "exact_present_source_required_fields") };

#undef SVP_INT
#undef SVP_NUM
#undef SVP_BOOL
#undef SVP_STR
#undef SVP_OBJECT
#undef SVP_LANE
#undef SVP_ENUM
#undef SVP_ARRAY
#undef SVP_MAP

static_assert(_countof(s_optic_fields) == field_count);

constexpr bool svp_field_order_valid()
{
	for (u32 i = 0; i < _countof(s_optic_fields); ++i)
		if (s_optic_fields[i].id != static_cast<EFieldId>(i))
			return false;
	return true;
}

constexpr u32 svp_source_count()
{
	u32 count = 0;
	for (const SFieldDescriptor& field : s_optic_fields)
		if (field.source_required)
			++count;
	return count;
}

constexpr bool svp_source_layout_valid()
{
	u32 source = 0;
	for (const SFieldDescriptor& field : s_optic_fields)
	{
		if (field.source_required)
		{
			if (field.id < field_reticle_type || field.id > field_mod_lane || static_cast<u32>(field.id - field_reticle_type) != source)
				return false;
			++source;
		}
		else if (field.id >= field_reticle_type && field.id <= field_mod_lane)
			return false;
	}
	return source == CSecondVPParams::optic_value_count;
}

static_assert(svp_field_order_valid());
static_assert(svp_source_count() == CSecondVPParams::optic_value_count);
static_assert(svp_source_layout_valid());

constexpr bool svp_same_text(LPCSTR left, LPCSTR right)
{
	while (*left && *left == *right)
		++left, ++right;
	return *left == *right;
}

// The Lua transport parses each field straight into its native OpticConfig storage.
using SOpticConfig = CSecondVPParams::OpticConfig;
static_assert(s_optic_fields[field_context].string_capacity == sizeof(SOpticConfig::context));
static_assert(s_optic_fields[field_weapon].string_capacity == sizeof(SOpticConfig::weapon));
static_assert(s_optic_fields[field_scope].string_capacity == sizeof(SOpticConfig::scope));
static_assert(s_optic_fields[field_diagnostic_scope].string_capacity == sizeof(SOpticConfig::diagnostic_scope));
static_assert(s_optic_fields[field_identity_source].string_capacity == sizeof(SOpticConfig::identity_source));
static_assert(s_optic_fields[field_profile_id].string_capacity == sizeof(SOpticConfig::profile_id));
static_assert(s_optic_fields[field_spec_section].string_capacity == sizeof(SOpticConfig::spec_section));
static_assert(s_optic_fields[field_model].string_capacity == sizeof(SOpticConfig::model));
static_assert(s_optic_fields[field_binding].string_capacity == sizeof(SOpticConfig::binding));
static_assert(s_optic_fields[field_binding_section].string_capacity == sizeof(SOpticConfig::binding_section));
static_assert(s_optic_fields[field_objective_offset].members && s_optic_fields[field_objective_offset].member_count == 4);
static_assert(s_optic_fields[field_mod_lane].members && s_optic_fields[field_mod_lane].member_count == 4);
static_assert(s_optic_fields[field_magnification_mode].enum_values && s_optic_fields[field_magnification_mode].enum_value_count == 3);
static_assert(s_optic_fields[field_magnifications].array_max <= sizeof(CSecondVPParams::OpticMagnifications::values) / sizeof(float));
static_assert(svp_same_text(s_optic_fields[field_sources].element_type, "string") &&
	s_optic_fields[field_sources].element_string_capacity == sizeof(SOpticConfig::source) / CSecondVPParams::optic_value_count);
static_assert(field_reticle_type - field_reticle_type == CSecondVPParams::optic_reticle_type);
static_assert(field_hybrid_reflex - field_reticle_type == CSecondVPParams::optic_hybrid_reflex);
static_assert(field_objective_offset - field_reticle_type == CSecondVPParams::optic_objective_offset);
static_assert(field_objective_mm - field_reticle_type == CSecondVPParams::optic_objective_mm);
static_assert(field_middle_grey - field_reticle_type == CSecondVPParams::optic_middle_grey);
static_assert(field_adapt_speed - field_reticle_type == CSecondVPParams::optic_adapt_speed);
static_assert(field_convergence_limit_m - field_reticle_type == CSecondVPParams::optic_convergence_limit_m);
static_assert(field_tunneling_parallax - field_reticle_type == CSecondVPParams::optic_tunneling_parallax);
static_assert(field_tunneling_min - field_reticle_type == CSecondVPParams::optic_tunneling_min);
static_assert(field_tunneling_max - field_reticle_type == CSecondVPParams::optic_tunneling_max);
static_assert(field_tunneling_softness - field_reticle_type == CSecondVPParams::optic_tunneling_softness);
static_assert(field_tracking_speed - field_reticle_type == CSecondVPParams::optic_tracking_speed);
static_assert(field_tracking_accel - field_reticle_type == CSecondVPParams::optic_tracking_accel);
static_assert(field_tracking_limit - field_reticle_type == CSecondVPParams::optic_tracking_limit);
static_assert(field_eye_relief_low - field_reticle_type == CSecondVPParams::optic_eye_relief_low);
static_assert(field_eye_relief_high - field_reticle_type == CSecondVPParams::optic_eye_relief_high);
static_assert(field_exit_pupil_low - field_reticle_type == CSecondVPParams::optic_exit_pupil_low);
static_assert(field_exit_pupil_high - field_reticle_type == CSecondVPParams::optic_exit_pupil_high);
static_assert(field_pupil_parity - field_reticle_type == CSecondVPParams::optic_pupil_parity);
static_assert(field_pupil_field_low - field_reticle_type == CSecondVPParams::optic_pupil_field_low);
static_assert(field_pupil_field_high - field_reticle_type == CSecondVPParams::optic_pupil_field_high);
static_assert(field_transmission - field_reticle_type == CSecondVPParams::optic_transmission);
static_assert(field_twilight_strength - field_reticle_type == CSecondVPParams::optic_twilight_strength);
static_assert(field_glass_tint_r - field_reticle_type == CSecondVPParams::optic_glass_tint_r);
static_assert(field_glass_tint_g - field_reticle_type == CSecondVPParams::optic_glass_tint_g);
static_assert(field_glass_tint_b - field_reticle_type == CSecondVPParams::optic_glass_tint_b);
static_assert(field_glass_tint_strength - field_reticle_type == CSecondVPParams::optic_glass_tint_strength);
static_assert(field_lens_coating - field_reticle_type == CSecondVPParams::optic_lens_coating);
static_assert(field_physical_min - field_reticle_type == CSecondVPParams::optic_physical_min);
static_assert(field_physical_max - field_reticle_type == CSecondVPParams::optic_physical_max);
static_assert(field_eye_coupling - field_reticle_type == CSecondVPParams::optic_eye_coupling);
static_assert(field_reticle_illum - field_reticle_type == CSecondVPParams::optic_reticle_illum);
static_assert(field_magnification_mode - field_reticle_type == CSecondVPParams::optic_magnification_mode);
static_assert(field_magnifications - field_reticle_type == CSecondVPParams::optic_magnifications);
static_assert(field_mod_lane - field_reticle_type == CSecondVPParams::optic_mod_lane);

u64 svp_hash_append(u64 hash, const void* data, size_t size)
{
	const u8* bytes = static_cast<const u8*>(data);
	for (size_t i = 0; i < size; ++i)
	{
		hash ^= bytes[i];
		hash *= 1099511628211ull;
	}
	return hash;
}
}

const CSecondVPParams::OpticFieldDescriptorArray& CSecondVPParams::OpticFieldDescriptors()
{
	return s_optic_fields;
}

LPCSTR CSecondVPParams::OpticFieldTypeName(EOpticFieldType type)
{
	switch (type)
	{
	case optic_type_integer:
		return "integer";
	case optic_type_number:
		return "number";
	case optic_type_boolean:
		return "boolean";
	case optic_type_string:
		return "string";
	case optic_type_objective:
		return "object";
	case optic_type_mode:
		return "enum";
	case optic_type_magnifications:
		return "array";
	case optic_type_lane:
		return "object";
	case optic_type_sources:
		return "map";
	default:
		return "unknown";
	}
}

static u64 svp_hash_optic_config(const CSecondVPParams::OpticConfig& config)
{
	u64 hash = 14695981039346656037ull;
	auto add = [&hash](const auto& value) { hash = svp_hash_append(hash, &value, sizeof(value)); };
	add(config.has_objective_offset);
	add(config.has_objective_mm);
	add(config.has_hybrid_reflex);
	add(config.hybrid_reflex);
	add(config.has_physical_range);
	add(config.has_mod_lane);
	add(config.zoom_type);
	add(config.reticle_type);
	add(config.weapon_id);
	add(config.objective_offset);
	add(config.objective_mm);
	add(config.middle_grey);
	add(config.adapt_speed);
	add(config.convergence_limit_m);
	add(config.tunneling_parallax);
	add(config.tunneling_min);
	add(config.tunneling_max);
	add(config.tunneling_softness);
	add(config.tracking_speed);
	add(config.tracking_accel_mm_s2);
	add(config.tracking_limit_mm);
	add(config.eye_relief_low_mm);
	add(config.eye_relief_high_mm);
	add(config.exit_pupil_low_mm);
	add(config.exit_pupil_high_mm);
	add(config.pupil_parity);
	add(config.pupil_field_low);
	add(config.pupil_field_high);
	add(config.transmission);
	add(config.twilight_strength);
	add(config.glass_tint_r);
	add(config.glass_tint_g);
	add(config.glass_tint_b);
	add(config.glass_tint_strength);
	add(config.lens_coating);
	add(config.apparent_field_tangent);
	add(config.bitmap_field_tangent);
	add(config.physical_min);
	add(config.physical_max);
	add(config.eye_coupling);
	add(config.reticle_illum);
	add(config.mod_lane);
	add(config.magnifications.mode);
	add(config.magnifications.count);
	hash = svp_hash_append(hash, config.magnifications.values, sizeof(config.magnifications.values[0]) * config.magnifications.count);
	add(config.context);
	add(config.weapon);
	add(config.scope);
	add(config.diagnostic_scope);
	add(config.identity_source);
	add(config.profile_id);
	add(config.spec_section);
	add(config.model);
	add(config.binding);
	add(config.binding_section);
	add(config.source);
	return hash;
}

static u32 svp_next_nonzero(u32& value)
{
	++value;
	if (!value)
		++value;
	return value;
}

// the generation after current, skipping zero (the never published record)
static u32 svp_next_generation(u32 current)
{
	return svp_next_nonzero(current);
}

static bool svp_optic_identity_matches(
	u32 context_token, const CSecondVPParams::OpticConfig& config, const CSecondVPParams::OpticConfig& current)
{
	return context_token && context_token == current.context_token && !xr_strcmp(config.context, current.context) &&
		!xr_strcmp(config.weapon, current.weapon) && config.weapon_id == current.weapon_id && !xr_strcmp(config.scope, current.scope) &&
		!xr_strcmp(config.identity_source, current.identity_source) && !xr_strcmp(config.diagnostic_scope, current.diagnostic_scope) &&
		config.zoom_type == current.zoom_type;
}

// a scope mode change drops the published optic
void CSecondVPParams::SetOpticScopeMode(u8 mode)
{
	if (m_optic_scope_mode == mode)
		return;
	m_optic_scope_mode = mode;
	xrCriticalSectionGuard guard(m_snapshot_lock);
	ResetOpticConfigLocked();
}

u32 CSecondVPParams::BeginOpticContext(
	LPCSTR context, LPCSTR weapon, u32 weapon_id, LPCSTR scope, u8 zoom_type, LPCSTR identity_source, LPCSTR diagnostic_scope)
{
	if (!IsOpticApiConnected())
		return 0;

	xrCriticalSectionGuard guard(m_snapshot_lock);
	OpticConfig next;
	next.typed_route = true;
	next.context_token = svp_next_nonzero(m_optic_token_counter);
	next.generation = svp_next_generation(m_optic_accepted.generation);
	next.session = GetSVPSession();
	next.zoom_type = zoom_type;
	next.weapon_id = weapon_id;
	xr_strcpy(next.context, sizeof(next.context), context ? context : "");
	xr_strcpy(next.weapon, sizeof(next.weapon), weapon ? weapon : "");
	xr_strcpy(next.scope, sizeof(next.scope), scope ? scope : "");
	xr_strcpy(next.identity_source, sizeof(next.identity_source), identity_source ? identity_source : "");
	xr_strcpy(next.diagnostic_scope, sizeof(next.diagnostic_scope), diagnostic_scope ? diagnostic_scope : "");
	next.fingerprint = svp_hash_optic_config(next);
	m_optic_accepted = next;
	return next.context_token;
}

bool CSecondVPParams::PrepareOpticConfig(u32 context_token, const OpticConfig& config, OpticPublication& publication)
{
	xrCriticalSectionGuard guard(m_snapshot_lock);
	const u32 session = GetSVPSession();
	if (!IsOpticApiConnected() || !m_optic_accepted.typed_route || m_optic_accepted.session != session ||
		!svp_optic_identity_matches(context_token, config, m_optic_accepted))
		return false;

	OpticConfig next = config;
	next.valid = true;
	next.typed_route = true;
	next.context_token = context_token;
	next.frame = u32(-1);
	next.session = session;
	next.fingerprint = svp_hash_optic_config(next);
	publication.base_generation = m_optic_accepted.generation;
	if (m_optic_accepted.valid && next.fingerprint == m_optic_accepted.fingerprint)
	{
		publication.accepted = m_optic_accepted;
		return true;
	}

	next.generation = svp_next_generation(m_optic_accepted.generation);
	publication.accepted = next;
	return true;
}

bool CSecondVPParams::PublishOpticConfig(u32 context_token, const OpticPublication& publication)
{
	xrCriticalSectionGuard guard(m_snapshot_lock);
	const u32 session = GetSVPSession();
	const OpticConfig& next = publication.accepted;
	// the base generation names the record this publication was prepared against
	if (!IsOpticApiConnected() || !m_optic_accepted.typed_route || m_optic_accepted.session != session ||
		m_optic_accepted.generation != publication.base_generation ||
		!svp_optic_identity_matches(context_token, next, m_optic_accepted) || next.session != session)
		return false;

	if (m_optic_accepted.valid && next.fingerprint == m_optic_accepted.fingerprint)
		return next.generation == m_optic_accepted.generation;
	if (next.generation != svp_next_generation(m_optic_accepted.generation))
		return false;

	m_optic_accepted = next;
	return true;
}

bool CSecondVPParams::ClearOpticConfig(u32 context_token)
{
	xrCriticalSectionGuard guard(m_snapshot_lock);
	if (!context_token || context_token != m_optic_accepted.context_token)
		return false;

	OpticConfig next;
	next.generation = svp_next_generation(m_optic_accepted.generation);
	next.fingerprint = svp_hash_optic_config(next);
	m_optic_accepted = next;
	return true;
}

void CSecondVPParams::InvalidateOpticConfig()
{
	xrCriticalSectionGuard guard(m_snapshot_lock);
	ResetOpticConfigLocked();
}

void CSecondVPParams::ResetOpticConfigLocked()
{
	OpticConfig next;
	next.generation = svp_next_generation(m_optic_accepted.generation);
	next.fingerprint = svp_hash_optic_config(next);
	m_optic_accepted = next;
}

bool CSecondVPParams::ReadOpticConfig(OpticConfig& config) const
{
	xrCriticalSectionGuard guard(m_snapshot_lock);
	config = m_optic_accepted;
	return config.valid;
}

void CSecondVPParams::LatchOpticConfig(u32 frame, u32 session)
{
	xrCriticalSectionGuard guard(m_snapshot_lock);
	if (m_optic_active.frame == frame)
		return;
	const bool enabled = IsOpticApiConnected();
	const OpticConfig& source = enabled ? m_optic_accepted : m_optic_neutral;
	// Published configuration and provenance are immutable within a generation.
	// Only the frame stamps change while the same optic remains active.
	if (m_optic_active.generation != source.generation || m_optic_active.typed_route != enabled)
		m_optic_active = source;
	m_optic_active.typed_route = enabled;
	m_optic_active.frame = frame;
	m_optic_active.session = session;
}

const CSecondVPParams::OpticConfig& CSecondVPParams::RenderOpticConfig() const
{
	return m_optic_active;
}

void CSecondVPParams::ReadOpticConfigState(OpticConfig& accepted, OpticConfig& active) const
{
	xrCriticalSectionGuard guard(m_snapshot_lock);
	accepted = m_optic_accepted;
	active = m_optic_active;
}
