// The Steam Audio level baker (src/xrSound/steam_audio_bake.h) run from extracted files on Linux, for our own bakes
// and tests. The game bakes with -steam_audio_bake <level>; this reads the same inputs from DATA instead of the game's
// file system: gamemtl.xr and levels/<level>/level.cform, level.ai. CONFIG is mod_system_steam_audio.ltx, read without
// mod overrides.
//   bake_level DATA CONFIG LEVEL OUTPUT.bin            bake
//   bake_level DATA CONFIG LEVEL PROBES.txt --plan      probes only, "x y z radius" in game coordinates
//   bake_level DATA CONFIG LEVEL OUTPUT.coarse.bin --coarse   the level's coarse path layer only
//   bake_level DATA CONFIG LEVEL OUTPUT.bin --both     regions into OUTPUT.bin and the coarse layer into OUTPUT.coarse.bin
//                                                      from one plan, like -steam_audio_bake
// Build: g++ -std=c++17 -O2 -msse4.2 -pthread -I sdk/include -I sdk/include/steamaudio tools/audio/bake_level.cpp
//   src/xrSound/steam_audio_bake.cpp src/xrSound/audio_cache_compress.cpp src/xrSound/audio_cache_decompress.cpp
//   -L <patched libphonon> -lphonon -lzstd
#include "../../src/xrSound/steam_audio_bake.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <map>
#include <sstream>
#include <thread>

using namespace SteamAudioBake;

namespace
{
std::vector<uint8_t> ReadFile(const std::string& path)
{
	std::ifstream file(path, std::ios::binary);
	if (!file)
		throw std::runtime_error("can not read " + path);
	return { std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>() };
}

std::string Trim(const std::string& s)
{
	const size_t a = s.find_first_not_of(" \t\r\n"), b = s.find_last_not_of(" \t\r\n");
	return a == std::string::npos ? std::string() : s.substr(a, b - a + 1);
}

std::string Lower(std::string s)
{
	for (char& c : s)
		c = char(tolower((unsigned char)c));
	return s;
}

std::vector<std::string> SplitList(const std::string& text)
{
	std::vector<std::string> items;
	std::stringstream stream(text);
	for (std::string item; std::getline(stream, item, ',');)
		if (!Trim(item).empty())
			items.push_back(Lower(Trim(item)));
	return items;
}

// gamemtl.xr: chunks {u32 id, u32 size}; materials in GAMEMTLS_CHUNK_MTLS (0x1002), each a chunk numbered from 0 with
// GAMEMTL_CHUNK_MAIN (0x1000: u32 id, name) and GAMEMTL_CHUNK_FLAGS (0x1001).
std::vector<LibraryMaterial> ReadLibrary(const std::vector<uint8_t>& file)
{
	const auto find = [](const uint8_t* data, size_t size, uint32_t id, const uint8_t*& at, uint32_t& length)
	{
		for (size_t p = 0; p + 8 <= size;)
		{
			uint32_t chunk;
			memcpy(&chunk, data + p, 4);
			memcpy(&length, data + p + 4, 4);
			if (p + 8 + length > size)
				return false;
			if ((chunk & 0x7fffffffu) == id)
				return at = data + p + 8, true;
			p += 8 + length;
		}
		return false;
	};
	const uint8_t* materials;
	uint32_t materials_size;
	if (!find(file.data(), file.size(), 0x1002, materials, materials_size))
		throw std::runtime_error("gamemtl.xr has no materials");
	std::vector<LibraryMaterial> library;
	const uint8_t *material, *main, *flags;
	uint32_t size, main_size, flags_size;
	for (uint32_t n = 0; find(materials, materials_size, n, material, size); ++n)
	{
		if (!find(material, size, 0x1000, main, main_size) || main_size < 5 || !find(material, size, 0x1001, flags, flags_size) ||
			flags_size < 4)
			throw std::runtime_error("gamemtl.xr has a broken material");
		uint32_t id, bits;
		memcpy(&id, main, 4);
		memcpy(&bits, flags, 4);
		const char* name = reinterpret_cast<const char*>(main + 4);
		library.push_back({ id, std::string(name, strnlen(name, main_size - 4)), (bits & (1u << 7)) != 0, (bits & (1u << 8)) != 0 });
	}
	return library;
}

// The sections of an .ltx file, each a map of its keys (sorted the way CInifile sorts them).
std::map<std::string, std::map<std::string, std::string>> ReadIni(const std::string& path)
{
	std::map<std::string, std::map<std::string, std::string>> ini;
	std::ifstream file(path);
	if (!file)
		throw std::runtime_error("can not read " + path);
	std::string line, section;
	while (std::getline(file, line))
	{
		line = Trim(line.substr(0, std::min(line.find(';'), line.find("//")))); // CInifile's comments
		if (line.empty())
			continue;
		if (line.rfind("#include", 0) == 0)
			throw std::runtime_error(path + ": #include is not read here: bake in the game");
		if (line[0] == '[')
			section = Lower(line.substr(1, line.find(']') - 1)); // CInifile lower-cases section names
		else
			ini[section][Trim(line.substr(0, line.find('=')))] = line.find('=') == std::string::npos ? "" : Trim(line.substr(line.find('=') + 1));
	}
	return ini;
}

// The game's loose material overrides (materials/*.ltx, GameMtlLib.cpp) set a library material's flag_passable and
// flag_dynamic, which decide the collision mesh. bake_level does not resolve CInifile's include and DLTX rules for
// them, so it refuses a loose section of a library material that sets either flag to another value than the library's
// or lists parents (which may pass one on). New materials, other keys and deletions leave the baked mesh as it is.
void RefuseMaterialFlagOverrides(const std::string& folder, const std::vector<LibraryMaterial>& library)
{
	std::map<std::string, const LibraryMaterial*> by_name;
	for (const LibraryMaterial& m : library)
		by_name[Lower(m.name)] = &m;
	std::error_code error;
	for (const auto& entry : std::filesystem::recursive_directory_iterator(folder, error))
	{
		std::ifstream file(entry.path());
		std::string line;
		const LibraryMaterial* material = nullptr;
		while (std::getline(file, line))
		{
			line = line.substr(0, std::min(line.find(';'), line.find("//")));
			line.erase(std::remove_if(line.begin(), line.end(), [](unsigned char c) { return std::isspace(c); }), line.end());
			line = Lower(line);
			const size_t open = line.find('[');
			if (!line.empty() && open == line.find_first_not_of("!@") && line.find(']') != std::string::npos)
			{
				const size_t close = line.find(']');
				const auto known = by_name.find(line.substr(open + 1, close - open - 1));
				material = known == by_name.end() || line.compare(0, 2, "!!") == 0 ? nullptr : known->second;
				if (material && close + 1 < line.size())
					throw std::runtime_error(entry.path().string() + " gives [" + material->name + "] parents: bake in the game");
				continue;
			}
			const size_t equals = line.find('=');
			if (!material || equals == std::string::npos)
				continue;
			const std::string key = line.substr(0, equals), value = line.substr(equals + 1, 7);
			const bool on = value == "on" || value == "yes" || value == "true" || value == "1"; // CInifile::r_bool
			if ((key == "flag_passable" && on != material->passable) || (key == "flag_dynamic" && on != material->dynamic))
				throw std::runtime_error(entry.path().string() + " changes " + key + " of [" + material->name + "]: bake in the game");
		}
	}
}

void ReadConfig(const std::string& path, const std::string& level, Inputs& in)
{
	auto ini = ReadIni(path);
	in.skip = SplitList(ini["steam_audio"]["skip_materials"]);
	in.materials.push_back({ "default", IPLMaterial{} });
	for (const auto& [key, value] : ini["steam_audio_materials"])
	{
		IPLMaterial m{};
		if (7 != sscanf(value.c_str(), "%f , %f , %f , %f , %f , %f , %f", &m.absorption[0], &m.absorption[1], &m.absorption[2], &m.scattering,
					 &m.transmission[0], &m.transmission[1], &m.transmission[2]))
			continue; // the game skips it too
		if (Lower(key) == "default")
			in.materials[0].material = m;
		else
			in.materials.push_back({ Lower(key), m });
	}
	const auto reader = [&ini](const char* section)
	{
		return [&lines = ini[section]](const char* key, auto& value)
		{
			if (lines.count(key))
				value = decltype(value + 0)(std::stod(lines[key]));
		};
	};
	const auto read = reader("steam_audio_bake");
	SteamAudioBakeIdentity::Placement& p = in.placement;
	read("spacing_narrow", p.spacing_narrow), read("spacing_stairs", p.spacing_stairs), read("spacing_covered", p.spacing_covered);
	read("spacing_open", p.spacing_open), read("max_probes", p.max_probes), read("overlap", p.overlap);
	SteamAudioBakeIdentity::Quality& q = in.quality;
	read("path_range", q.path_range), read("vis_range", q.vis_range), read("vis_radius", q.vis_radius), read("vis_threshold", q.vis_threshold);
	read("reverb_rays", q.reverb_rays), read("reverb_bounces", q.reverb_bounces), read("reverb_simulated", q.reverb_simulated);
	const auto read_coarse = reader("steam_audio_bake_coarse");
	SteamAudioBakeIdentity::Coarse& c = in.coarse;
	read_coarse("radius", c.radius), read_coarse("vis_range", c.vis_range);
	read_coarse("path_range", c.path_range), read_coarse("max_probes", in.coarse_max_probes);
	in.config_hash = SteamAudioBakeIdentity::ConfigHash(in.materials, in.skip, in.placement, in.quality);
	in.coarse_config_hash = SteamAudioBakeIdentity::CoarseConfigHash(in.materials, in.skip, in.placement, in.quality, in.coarse);
	// steam_audio_bake_sources.ltx beside the config: the level's section, one "x, y, z[, up x, up y, up z]" line per
	// fixed sound. The game's ini reader sorts a section's lines and drops repeats; so does the map.
	const std::string sources_path = path.substr(0, path.find_last_of("/\\") + 1) + "steam_audio_bake_sources.ltx";
	const auto sources = std::ifstream(sources_path) ? ReadIni(sources_path) : decltype(ini){};
	if (sources.count(level))
		for (const auto& [line, value] : sources.at(level))
		{
			SteamAudioBake::Source s;
			if (!SteamAudioBake::ParseSource(line.c_str(), s))
				throw std::runtime_error(sources_path + " [" + level + "]: a line is not x, y, z[, up x, up y, up z]");
			in.sources.push_back(s);
		}
}

Api LinkedApi()
{
	Api api;
#define STEAM_AUDIO_BAKE_LINK(name) api.name = &::name;
	STEAM_AUDIO_BAKE_API(STEAM_AUDIO_BAKE_LINK)
#undef STEAM_AUDIO_BAKE_LINK
	return api;
}
} // namespace

int main(int argc, char** argv)
try
{
	setvbuf(stdout, nullptr, _IOLBF, 0);
	const std::string option = argc == 6 ? argv[5] : "";
	const bool plan_only = option == "--plan";
	if (argc != 5 && !plan_only && option != "--coarse" && option != "--both")
		throw std::runtime_error("usage: bake_level DATA CONFIG LEVEL OUTPUT [--plan | --coarse | --both]");
	const std::string data = argv[1], level = argv[3];
	if (level.empty() || level.find_first_of("/\\.") != std::string::npos)
		throw std::runtime_error("LEVEL must be a level folder name");
	const std::vector<uint8_t> cform = ReadFile(data + "/levels/" + level + "/level.cform");
	const std::vector<uint8_t> ai = ReadFile(data + "/levels/" + level + "/level.ai");
	Inputs in{};
	in.cform = { cform.data(), cform.size() };
	in.ai = { ai.data(), ai.size() };
	in.library = ReadLibrary(ReadFile(data + "/gamemtl.xr"));
	RefuseMaterialFlagOverrides(data + "/materials", in.library);
	ReadConfig(argv[2], level, in);
	in.threads = std::max(1u, std::thread::hardware_concurrency());
	in.log = [](const char* line) { puts(line); };
	if (!plan_only)
	{
		std::string error;
		const bool coarse = option == "--coarse", both = option == "--both";
		std::string out = argv[4], coarse_out = out;
		if (both)
			coarse_out = (out.size() > 4 && out.compare(out.size() - 4, 4, ".bin") == 0 ? out.substr(0, out.size() - 4) : out) + ".coarse.bin";
		if (!Bake(in, LinkedApi(), coarse ? nullptr : out.c_str(), coarse || both ? coarse_out.c_str() : nullptr, error))
			throw std::runtime_error(error);
		return 0;
	}
	const Level parsed = ReadLevel(in);
	const std::vector<IPLSphere> probes = PlanProbes(parsed, in, PlaceSeeds(parsed, in));
	std::ofstream out(argv[4]);
	out.precision(9);
	for (const IPLSphere& p : probes)
		out << p.center.x << ' ' << p.center.y << ' ' << -p.center.z << ' ' << p.radius << '\n';
	if (!out)
		throw std::runtime_error("can not write the probes");
	printf("%zu probes\n", probes.size());
	return 0;
}
catch (const std::exception& e)
{
	fprintf(stderr, "bake_level: %s\n", e.what());
	return 1;
}
