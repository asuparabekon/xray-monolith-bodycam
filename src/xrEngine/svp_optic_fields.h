#pragma once

#include "svp_state.h"

// Short names for the optic schema enums, shared by the descriptor table (svp_state.cpp)
// and the Lua transport (xrGame/svp_optic_config_script.cpp).
namespace svp_optic_schema
{
using EFieldType = CSecondVPParams::EOpticFieldType;
using EFieldId = CSecondVPParams::EOpticFieldId;
using SObjectMemberDescriptor = CSecondVPParams::OpticObjectMemberDescriptor;
using SFieldDescriptor = CSecondVPParams::OpticFieldDescriptor;

constexpr auto type_integer = CSecondVPParams::optic_type_integer;
constexpr auto type_number = CSecondVPParams::optic_type_number;
constexpr auto type_boolean = CSecondVPParams::optic_type_boolean;
constexpr auto type_string = CSecondVPParams::optic_type_string;
constexpr auto type_objective = CSecondVPParams::optic_type_objective;
constexpr auto type_mode = CSecondVPParams::optic_type_mode;
constexpr auto type_magnifications = CSecondVPParams::optic_type_magnifications;
constexpr auto type_lane = CSecondVPParams::optic_type_lane;
constexpr auto type_sources = CSecondVPParams::optic_type_sources;

constexpr auto field_context_token = CSecondVPParams::optic_field_context_token;
constexpr auto field_context = CSecondVPParams::optic_field_context;
constexpr auto field_weapon = CSecondVPParams::optic_field_weapon;
constexpr auto field_weapon_id = CSecondVPParams::optic_field_weapon_id;
constexpr auto field_scope = CSecondVPParams::optic_field_scope;
constexpr auto field_diagnostic_scope = CSecondVPParams::optic_field_diagnostic_scope;
constexpr auto field_identity_source = CSecondVPParams::optic_field_identity_source;
constexpr auto field_zoom_type = CSecondVPParams::optic_field_zoom_type;
constexpr auto field_profile_id = CSecondVPParams::optic_field_profile_id;
constexpr auto field_spec_section = CSecondVPParams::optic_field_spec_section;
constexpr auto field_model = CSecondVPParams::optic_field_model;
constexpr auto field_binding = CSecondVPParams::optic_field_binding;
constexpr auto field_binding_section = CSecondVPParams::optic_field_binding_section;
constexpr auto field_reticle_type = CSecondVPParams::optic_field_reticle_type;
constexpr auto field_hybrid_reflex = CSecondVPParams::optic_field_hybrid_reflex;
constexpr auto field_objective_offset = CSecondVPParams::optic_field_objective_offset;
constexpr auto field_objective_mm = CSecondVPParams::optic_field_objective_mm;
constexpr auto field_middle_grey = CSecondVPParams::optic_field_middle_grey;
constexpr auto field_adapt_speed = CSecondVPParams::optic_field_adapt_speed;
constexpr auto field_convergence_limit_m = CSecondVPParams::optic_field_convergence_limit_m;
constexpr auto field_tunneling_parallax = CSecondVPParams::optic_field_tunneling_parallax;
constexpr auto field_tunneling_min = CSecondVPParams::optic_field_tunneling_min;
constexpr auto field_tunneling_max = CSecondVPParams::optic_field_tunneling_max;
constexpr auto field_tunneling_softness = CSecondVPParams::optic_field_tunneling_softness;
constexpr auto field_tracking_speed = CSecondVPParams::optic_field_tracking_speed;
constexpr auto field_tracking_accel = CSecondVPParams::optic_field_tracking_accel;
constexpr auto field_tracking_limit = CSecondVPParams::optic_field_tracking_limit;
constexpr auto field_eye_relief_low = CSecondVPParams::optic_field_eye_relief_low;
constexpr auto field_eye_relief_high = CSecondVPParams::optic_field_eye_relief_high;
constexpr auto field_exit_pupil_low = CSecondVPParams::optic_field_exit_pupil_low;
constexpr auto field_exit_pupil_high = CSecondVPParams::optic_field_exit_pupil_high;
constexpr auto field_pupil_parity = CSecondVPParams::optic_field_pupil_parity;
constexpr auto field_pupil_field_low = CSecondVPParams::optic_field_pupil_field_low;
constexpr auto field_pupil_field_high = CSecondVPParams::optic_field_pupil_field_high;
constexpr auto field_transmission = CSecondVPParams::optic_field_transmission;
constexpr auto field_twilight_strength = CSecondVPParams::optic_field_twilight_strength;
constexpr auto field_glass_tint_r = CSecondVPParams::optic_field_glass_tint_r;
constexpr auto field_glass_tint_g = CSecondVPParams::optic_field_glass_tint_g;
constexpr auto field_glass_tint_b = CSecondVPParams::optic_field_glass_tint_b;
constexpr auto field_glass_tint_strength = CSecondVPParams::optic_field_glass_tint_strength;
constexpr auto field_lens_coating = CSecondVPParams::optic_field_lens_coating;
constexpr auto field_apparent_field_tangent = CSecondVPParams::optic_field_apparent_field_tangent;
constexpr auto field_bitmap_field_tangent = CSecondVPParams::optic_field_bitmap_field_tangent;
constexpr auto field_physical_min = CSecondVPParams::optic_field_physical_min;
constexpr auto field_physical_max = CSecondVPParams::optic_field_physical_max;
constexpr auto field_eye_coupling = CSecondVPParams::optic_field_eye_coupling;
constexpr auto field_reticle_illum = CSecondVPParams::optic_field_reticle_illum;
constexpr auto field_magnification_mode = CSecondVPParams::optic_field_magnification_mode;
constexpr auto field_magnifications = CSecondVPParams::optic_field_magnifications;
constexpr auto field_mod_lane = CSecondVPParams::optic_field_mod_lane;
constexpr auto field_sources = CSecondVPParams::optic_field_sources;
constexpr auto field_count = CSecondVPParams::optic_field_count;
}
