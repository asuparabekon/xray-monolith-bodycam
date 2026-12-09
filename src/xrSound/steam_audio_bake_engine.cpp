// The engine's side of -steam_audio_bake: the level's files from the game's file system, the settings from its
// configs, Steam Audio from phonon.dll; the baking itself is steam_audio_bake.cpp, which keeps its exceptions inside.
#include "stdafx.h"
#pragma hdrstop

#include "steam_audio_internal.h"
#include "steam_audio_bake.h"

#include <thread>

namespace SteamAudio
{
namespace
{
// To the log, and to the console window the baker opens: a modder watches a long bake there.
void Report(const char* line)
{
	Msg("[STEAM-AUDIO-BAKE] %s", line);
	DWORD written;
	const HANDLE console = GetStdHandle(STD_OUTPUT_HANDLE);
	WriteConsoleA(console, line, DWORD(xr_strlen(line)), &written, nullptr);
	WriteConsoleA(console, "\r\n", 2, &written, nullptr);
}

int Fail(const char* format, LPCSTR detail)
{
	string512 line;
	xr_sprintf(line, format, detail);
	Report(line);
	xrLogger::FlushLog();
	return 1;
}

// A level file's bytes; empty when the level lacks it.
xr_vector<u8> ReadLevelFile(LPCSTR level, LPCSTR file)
{
	string_path name;
	xr_sprintf(name, "%s\\%s", level, file);
	xr_vector<u8> bytes;
	if (!FS.exist("$game_levels$", name))
		return bytes;
	IReader* reader = FS.r_open("$game_levels$", name);
	if (!reader)
		return bytes;
	bytes.assign((const u8*)reader->pointer(), (const u8*)reader->pointer() + reader->length());
	FS.r_close(reader);
	return bytes;
}
} // namespace

int BakeLevel(LPCSTR level, bool coarse_only, const BakeMaterial* library, u32 count)
{
	AllocConsole();
	if (!level || !*level || strpbrk(level, "/\\.:"))
		return Fail("-steam_audio_bake needs a level folder name, such as l01_escape; got '%s'", level ? level : "");
	FS.load_all_unloaded_archives();
	const xr_vector<u8> cform = ReadLevelFile(level, "level.cform"), ai = ReadLevelFile(level, "level.ai");
	if (cform.empty() || ai.empty())
		return Fail("%s has no level.cform and level.ai in gamedata\\levels", level);
	HMODULE phonon = LoadPhonon();
	if (!phonon)
		return Fail("phonon.dll is not next to the engine%s", "");
	SteamAudioBake::Api api;
#define STEAM_AUDIO_BAKE_LOAD(name) \
	api.name = reinterpret_cast<decltype(api.name)>(GetProcAddress(phonon, #name)); \
	if (!api.name) \
		return Fail("phonon.dll has no %s", #name);
	STEAM_AUDIO_BAKE_API(STEAM_AUDIO_BAKE_LOAD)
#undef STEAM_AUDIO_BAKE_LOAD

	LoadConfig();
	SteamAudioBake::Inputs in{};
	in.cform = { cform.data(), cform.size() };
	in.ai = { ai.data(), ai.size() };
	for (u32 i = 0; i < count; ++i)
		in.library.push_back({ library[i].id, library[i].name, library[i].passable, library[i].dynamic });
	for (const AcousticMaterial& m : g_config.materials)
		in.materials.push_back({ m.key.c_str(), m.material });
	for (const xr_string& part : g_config.skip)
		in.skip.push_back(part.c_str());
	in.placement = g_config.bake;
	in.quality = g_config.quality;
	in.coarse = g_config.coarse;
	if (pSettings->line_exist("steam_audio_bake_coarse", "max_probes"))
		in.coarse_max_probes = pSettings->r_s32("steam_audio_bake_coarse", "max_probes");
	in.config_hash = ConfigHash();
	in.coarse_config_hash = CoarseConfigHash();
	// steam_audio_bake_sources.ltx: the level's section, one "x, y, z" or "x, y, z, up x, up y, up z" line per fixed sound
	// (tools/audio/fixed_sources.py).
	string_path sources_path;
	if (FS.exist(sources_path, "$game_config$", "steam_audio_bake_sources.ltx"))
	{
		CInifile sources(sources_path, TRUE, TRUE, FALSE);
		if (sources.section_exist(level))
			for (const CInifile::Item& item : sources.r_section(level).Data)
			{
				SteamAudioBake::Source s;
				if (!SteamAudioBake::ParseSource(item.first.c_str(), s))
					return Fail("steam_audio_bake_sources.ltx [%s]: a line is not x, y, z[, up x, up y, up z]", level);
				in.sources.push_back(s);
			}
	}
	in.threads = std::max(1u, std::thread::hardware_concurrency());
	in.log = Report;

	string_path path, coarse;
	string512 line;
	BakedPath(path, level);
	xr_sprintf(line, "%s.coarse", level);
	BakedPath(coarse, line);
	VerifyPath(path);
	xr_sprintf(line, "baking %s into %s", level, coarse_only ? coarse : path);
	Report(line);
	std::string error;
	const u32 start = timeGetTime();
	if (!SteamAudioBake::Bake(in, api, coarse_only ? nullptr : path, coarse, error))
		return Fail("failed: %s", error.c_str());
	const u32 minutes = (timeGetTime() - start) / 60000;
	if (coarse_only)
		xr_sprintf(line, "done in %u min. Copy %s.coarse.bin to your mod's gamedata\\steam_audio", minutes, level);
	else
		xr_sprintf(line, "done in %u min. Copy %s.bin and %s.coarse.bin to your mod's gamedata\\steam_audio", minutes, level, level);
	Report(line);
	xrLogger::FlushLog();
	return 0;
}
} // namespace SteamAudio
