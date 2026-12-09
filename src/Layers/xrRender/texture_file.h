#pragma once
// The .dds CRender::texture_load reads for a texture name. Every path that must read the file the loader
// draws (streaming, transition reuse, audio-test placeholders, reticle atlases) resolves it here.

// A level or saved texture overrides the global one.
inline bool texture_file_override(string_path& path, LPCSTR name)
{
	return FS.exist(path, "$level$", name, ".dds") || FS.exist(path, "$game_saves$", name, ".dds");
}

inline bool texture_file(string_path& path, LPCSTR name)
{
	return texture_file_override(path, name) || FS.exist(path, "$game_textures$", name, ".dds");
}

// texture_load draws a default bump map instead: the bump map is missing from $game_textures$, or
// -no_bump_mode2 (every bump map) / -no_bump_mode1 (_bump# maps) replaces it.
inline bool texture_bump_replaced(string_path& path, LPCSTR name)
{
	return strstr(name, "_bump") &&
		(!FS.exist(path, "$game_textures$", name, ".dds") || Core.ParamsData.test(ECoreParams::no_bump_mode2) ||
			(Core.ParamsData.test(ECoreParams::no_bump_mode1) && strstr(name, "_bump#")));
}
