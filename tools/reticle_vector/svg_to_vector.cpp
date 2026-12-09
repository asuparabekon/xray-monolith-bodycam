// Command-line front end of the engine's vector reticle build (src/Layers/xrRender/reticle_vector): writes the
// reticle atlas .dds the engine builds in memory when it finds <texture>.svg.
//
//   svg_to_vector <drawing.svg> <out.dds>
//   svg_to_vector --all <reticles dir> <textures dir>
//
// The settings are <drawing>.reticle.ini beside the drawing. --all builds every <name>.svg under the reticles
// folder into <textures dir>/<name>.dds, the name being the game texture path (as the engine finds them).
// Exit 0 with the notes on stdout (warnings on stderr); 1 with the errors on stderr.
#include "../../src/Layers/xrRender/reticle_vector/reticle_vector.h"

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <sstream>

namespace fs = std::filesystem;

namespace
{
std::vector<std::uint8_t> read_bytes(const fs::path& path)
{
	std::ifstream f(path, std::ios::binary);
	return { std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>() };
}

std::string read_text(const fs::path& path)
{
	const auto bytes = read_bytes(path);
	return { bytes.begin(), bytes.end() };
}

bool build(const fs::path& svg, const fs::path& dds, const std::string& texture_name)
{
	fs::path ini = svg;
	ini.replace_extension(".reticle.ini");
	const auto read = [&](const std::string& relative) { return read_bytes(ini.parent_path() / relative); };
	reticle_vector::Texture texture;
	reticle_vector::Report report;
	const bool ok = reticle_vector::Build(texture_name, read_text(svg), read_text(ini), read, texture, report);
	for (const auto& w : report.warnings)
		std::fprintf(stderr, "warning: %s: %s\n", texture_name.c_str(), w.c_str());
	if (!ok)
	{
		for (const auto& e : report.errors)
			std::fprintf(stderr, "error: %s\n", e.c_str());
		return false;
	}
	const auto bytes = reticle_vector::DdsFile(texture);
	std::error_code ec;
	fs::create_directories(dds.parent_path(), ec);
	std::ofstream f(dds, std::ios::binary);
	if (!f.write(reinterpret_cast<const char*>(bytes.data()), std::streamsize(bytes.size())))
	{
		std::fprintf(stderr, "error: could not write %s\n", dds.string().c_str());
		return false;
	}
	for (const auto& n : report.notes)
		std::printf("%s: %s\n", texture_name.c_str(), n.c_str());
	return true;
}
}

int main(int argc, char** argv)
{
	const std::vector<std::string> args(argv + 1, argv + argc);
	if (args.size() == 3 && args[0] == "--all")
	{
		const fs::path source = args[1];
		std::vector<fs::path> drawings;
		for (const auto& entry : fs::recursive_directory_iterator(source))
			if (entry.is_regular_file() && entry.path().extension() == ".svg")
				drawings.push_back(entry.path());
		std::sort(drawings.begin(), drawings.end());
		if (drawings.empty())
		{
			std::fprintf(stderr, "error: no .svg under %s\n", source.string().c_str());
			return 1;
		}
		bool ok = true;
		for (const auto& svg : drawings)
		{
			fs::path name = fs::relative(svg, source).replace_extension();
			std::string texture = name.generic_string();
			std::replace(texture.begin(), texture.end(), '/', '\\');
			ok = build(svg, fs::path(args[2]) / name.concat(".dds"), texture) && ok;
		}
		return ok ? 0 : 1;
	}
	if (args.size() == 2)
		return build(args[0], args[1], fs::path(args[0]).stem().string()) ? 0 : 1;
	std::fprintf(stderr,
		"usage: svg_to_vector <drawing.svg> <out.dds>\n"
		"       svg_to_vector --all <reticles dir> <textures dir>\n");
	return 2;
}
