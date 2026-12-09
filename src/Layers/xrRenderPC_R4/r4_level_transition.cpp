#include "stdafx.h"
#include "r4.h"
#include "../../xrCore/perf_slow_event.h"
#include "../../xrEngine/xrLevel.h"
#include "../xrRender/ResourceManager.h"
#include "../xrRender/dxRenderDeviceRender.h"

// Textures the destination level also uses are kept across a level change.

void CRender::FinishLevelTransition()
{
	dxRenderDeviceRender::Instance().Resources->ReleaseTransitionTextures();
}

void CRender::PrepareLevelTransition(LPCSTR destination)
{
	auto* resources = dxRenderDeviceRender::Instance().Resources;
	resources->ReleaseTransitionTextures();
	if (strstr(Core.Params, "-no_texture_transition_reuse") || !destination || !destination[0] || psDeviceFlags2.test(rsClearAllResources))
		return;
	PERF_SCOPE("level_component", "prepare destination texture reuse");
	// Resolve through the live VFS without changing $level$ or loading an archive
	// into a running level. If unavailable, ordinary loading remains authoritative.
	string_path relative, path;
	strconcat(sizeof(relative), relative, destination, "\\level");
	if (!FS.exist(path, "$game_levels$", relative))
	{
		Msg("[PERF-TEXTURE-REUSE] phase=prepare destination=%s unavailable=1", destination);
		return;
	}
	IReader* level = FS.r_open(path);
	if (!level)
		return;
	IReader* chunk = level->open_chunk(fsL_SHADERS);
	xr_set<xr_string> names;
	if (chunk && chunk->length() >= 4)
	{
		const u32 count = chunk->r_u32();
		if (count <= 100000)
			for (u32 i = 0; i < count; ++i)
			{
				const char* begin = static_cast<const char*>(chunk->pointer());
				const auto left = chunk->length() - chunk->tell();
				const char* end = static_cast<const char*>(memchr(begin, 0, left));
				if (!end || end - begin >= 512)
					break;
				const char* slash = static_cast<const char*>(memchr(begin, '/', end - begin));
				if (slash)
				{
					xr_string list(slash + 1, u32(end - slash - 1));
					size_t start = 0;
					while (start < list.size())
					{
						const size_t comma = list.find(',', start);
						xr_string name = list.substr(start, comma == xr_string::npos ? xr_string::npos : comma - start);
						if (!name.empty() && name.size() < sizeof(string_path))
							names.insert(name);
						if (comma == xr_string::npos)
							break;
						start = comma + 1;
					}
				}
				chunk->advance(u32(end - begin) + 1);
			}
	}
	if (chunk)
		chunk->close();
	FS.r_close(level);
	// Expand immutable bump/detail metadata without creating any texture/shader.
	xr_set<xr_string> dependencies = names;
	for (const auto& name : names)
	{
		LPCSTR detail = nullptr;
		R_constant_setup* setup = nullptr;
		if (resources->m_textures_description.GetDetailTexture(name.c_str(), detail, setup) && detail)
			dependencies.insert(detail);
	}
	for (const auto& name : dependencies)
	{
		resources->RetainTransitionTexture(name.c_str());
		const shared_str bump = resources->m_textures_description.GetBumpName(name.c_str());
		if (bump.size())
		{
			resources->RetainTransitionTexture(*bump);
			xr_string extra = *bump;
			extra += "#";
			resources->RetainTransitionTexture(extra.c_str());
		}
	}
	Msg("[PERF-TEXTURE-REUSE] phase=prepare destination=%s base_names=%u dependencies=%u", destination, u32(names.size()),
		u32(dependencies.size()));
	resources->ValidateTransitionTextures();
}
