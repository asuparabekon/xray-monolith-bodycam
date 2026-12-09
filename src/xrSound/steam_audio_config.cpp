#include "stdafx.h"
#pragma hdrstop

#include "steam_audio_internal.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>

// Configuration and material table loading for Steam Audio ([steam_audio], [steam_audio_materials],
// [steam_audio_material_physics], [steam_audio_bake*], [steam_audio_directivity]).
namespace SteamAudio
{
Config g_config;

xr_vector<xr_string> SplitList(LPCSTR text)
{
	xr_vector<xr_string> items;
	if (!text)
		return items;
	xr_string item;
	for (LPCSTR c = text;; ++c)
	{
		if (*c == ',' || *c == 0)
		{
			const size_t first = item.find_first_not_of(" \t");
			const size_t last = item.find_last_not_of(" \t");
			if (first != xr_string::npos)
			{
				xr_string trimmed = item.substr(first, last - first + 1);
				std::transform(
					trimmed.begin(), trimmed.end(), trimmed.begin(), [](char ch) { return char(tolower(static_cast<unsigned char>(ch))); });
				items.push_back(trimmed);
			}
			item.clear();
			if (*c == 0)
				break;
		}
		else
			item += *c;
	}
	return items;
}

// Per-material physics table for local transmission and ground effect: Steam Audio's transmission is amplitude per face,
// so energy through a two-face wall is transmission^4.
void BuildPhysicsTable()
{
	g_config.physics.clear();
	for (const AcousticMaterial& m : g_config.materials)
	{
		Physics::MaterialPhysics p;
		for (int b = 0; b < Physics::kBands; ++b)
		{
			p.transmission[b] = std::pow(m.material.transmission[b], 4.f);
			p.absorption[b] = m.material.absorption[b];
		}
		LPCSTR table = "steam_audio_material_physics";
		if (pSettings && pSettings->line_exist(table, m.key.c_str()))
			sscanf(pSettings->r_string(table, m.key.c_str()), "%f,%f", &p.reference_thickness, &p.flow_resistivity);
		p.reference_thickness = std::max(p.reference_thickness, 1e-4f);
		g_config.physics.push_back(p);
	}
}

void ReadConfig()
{
	g_config.materials.push_back({ "default", IPLMaterial{} });
	LPCSTR section = "steam_audio";
	g_config.sources = SplitList(pSettings->r_string(section, "sources"));
	g_config.dry = SplitList(pSettings->r_string(section, "dry"));
	g_config.tails = SplitList(pSettings->r_string(section, "tails"));
	g_config.distant = SplitList(pSettings->r_string(section, "distant"));
	g_config.loudspeaker = SplitList(pSettings->r_string(section, "loudspeaker"));
	g_config.skip = SplitList(pSettings->r_string(section, "skip_materials"));
	LPCSTR table = "steam_audio_materials";
	for (const auto& item : pSettings->r_section(table).Data)
	{
		IPLMaterial m{};
		if (7 !=
			sscanf(item.second.c_str(), "%f,%f,%f,%f,%f,%f,%f", &m.absorption[0], &m.absorption[1], &m.absorption[2], &m.scattering,
				&m.transmission[0], &m.transmission[1], &m.transmission[2]))
		{
			Msg("! [STEAM-AUDIO] [%s] %s: expected 7 numbers", table, item.first.c_str());
			continue;
		}
		xr_string key = item.first.c_str();
		std::transform(key.begin(), key.end(), key.begin(), [](char ch) { return char(tolower(static_cast<unsigned char>(ch))); });
		if (key == "default")
			g_config.materials[0].material = m;
		else
			g_config.materials.push_back({ key, m });
	}
	LPCSTR bake = "steam_audio_bake";
	if (pSettings->section_exist(bake))
	{
		const auto read = [bake](LPCSTR line, float& value)
		{
			if (pSettings->line_exist(bake, line))
				value = pSettings->r_float(bake, line);
		};
		const auto read_int = [bake](LPCSTR line, int& value)
		{
			if (pSettings->line_exist(bake, line))
				value = pSettings->r_s32(bake, line);
		};
		SteamAudioBakeIdentity::Placement& b = g_config.bake;
		read("spacing_narrow", b.spacing_narrow);
		read("spacing_stairs", b.spacing_stairs);
		read("spacing_covered", b.spacing_covered);
		read("spacing_open", b.spacing_open);
		read_int("max_probes", b.max_probes);
		read("overlap", b.overlap);
		SteamAudioBakeIdentity::Quality& q = g_config.quality;
		read("path_range", q.path_range);
		read("vis_range", q.vis_range);
		read("vis_radius", q.vis_radius);
		read("vis_threshold", q.vis_threshold);
		read_int("reverb_rays", q.reverb_rays);
		read_int("reverb_bounces", q.reverb_bounces);
		read("reverb_simulated", q.reverb_simulated);
	}
	LPCSTR coarse = "steam_audio_bake_coarse";
	if (pSettings->section_exist(coarse))
	{
		const auto read = [coarse](LPCSTR line, float& value)
		{
			if (pSettings->line_exist(coarse, line))
				value = pSettings->r_float(coarse, line);
		};
		SteamAudioBakeIdentity::Coarse& c = g_config.coarse;
		read("radius", c.radius);
		read("vis_range", c.vis_range);
		read("path_range", c.path_range);
	}
	LPCSTR directivity = "steam_audio_directivity";
	if (pSettings->section_exist(directivity))
	{
		if (pSettings->line_exist(directivity, "voice"))
			g_config.voice = SplitList(pSettings->r_string(directivity, "voice"));
		const auto read = [directivity](LPCSTR line, float& value)
		{
			if (pSettings->line_exist(directivity, line))
				value = pSettings->r_float(directivity, line);
		};
		read("voice_weight", g_config.voice_weight);
		read("voice_power", g_config.voice_power);
		read("gunfire_weight", g_config.gunfire_weight);
		read("gunfire_power", g_config.gunfire_power);
	}
	BuildPhysicsTable();
}

void LoadConfig()
{
	static std::once_flag once; // gunfire_tails may read skip_materials before Steam Audio starts
	std::call_once(once, ReadConfig);
}

// Prefix match where `*` stands for one path component (a weapon's folder).
bool MatchesPattern(LPCSTR name, LPCSTR pattern)
{
	for (; *pattern; ++pattern, ++name)
	{
		if (*pattern == '*')
		{
			for (LPCSTR end = name;; ++end)
			{
				if (MatchesPattern(end, pattern + 1))
					return true;
				if (!*end || *end == '\\')
					return false;
			}
		}
		if (*name != *pattern)
			return false;
	}
	return true;
}

bool MatchesPrefix(LPCSTR file_name, const xr_vector<xr_string>& prefixes)
{
	if (!file_name)
		return false;
	string_path name;
	xr_strcpy(name, file_name);
	xr_strlwr(name);
	for (const xr_string& prefix : prefixes)
		if (MatchesPattern(name, prefix.c_str()))
			return true;
	return false;
}

bool SkipsMaterial(LPCSTR name)
{
	LoadConfig();
	for (const xr_string& part : g_config.skip)
		if (strstr(name, part.c_str()))
			return true;
	return false;
}
} // namespace SteamAudio
