#pragma once

namespace luabind
{
class object;
}

void svp_optic_api_connect();
luabind::object svp_optic_api_describe();
luabind::object svp_validate_optic_fields(const luabind::object& table);
luabind::object svp_validate_optic_profile(const luabind::object& table);
bool svp_optic_context_live(double context_token);
u32 svp_begin_optic_context(
	LPCSTR context, LPCSTR weapon, double weapon_id, LPCSTR scope, double zoom_type, LPCSTR identity_source, LPCSTR diagnostic_scope);
luabind::object svp_apply_optic_profile(double context_token, const luabind::object& table);
bool svp_clear_optic_profile(double context_token);
luabind::object svp_current_optic_profile();
