#include "stdafx.h"
#include "steam_audio_debug.h"
#include "../xrSound/steam_audio.h"
#include "device.h"
#include <imgui.h>

#include <algorithm>
#include <cmath>

// Debug-only SDK validation hops and source status. Draws a cached simulation snapshot.
namespace SteamAudioDebug
{
namespace
{
const ImU32 kHopOpen = IM_COL32(60, 230, 90, 230);
const ImU32 kHopBlocked = IM_COL32(240, 60, 60, 230);
const ImU32 kSource = IM_COL32(255, 210, 40, 255);

// World point to clip space; false when behind the camera.
bool Clip(const Fvector& p, Fvector4& out)
{
	Device.mFullTransform.transform(out, p);
	return out.w > 0.05f;
}

ImVec2 ToScreen(const Fvector4& c)
{
	return ImVec2((c.x / c.w * 0.5f + 0.5f) * float(Device.dwWidth), (0.5f - c.y / c.w * 0.5f) * float(Device.dwHeight));
}

// A world line, cut at the near plane.
void Line(ImDrawList* draw, const Fvector& a, const Fvector& b, ImU32 colour, float thickness)
{
	Fvector4 ca, cb;
	const bool va = Clip(a, ca);
	const bool vb = Clip(b, cb);
	if (!va && !vb)
		return;
	if (va != vb)
	{
		const float t = (0.05f - ca.w) / (cb.w - ca.w);
		Fvector4& behind = va ? cb : ca;
		behind.x = ca.x + (cb.x - ca.x) * t;
		behind.y = ca.y + (cb.y - ca.y) * t;
		behind.z = ca.z + (cb.z - ca.z) * t;
		behind.w = 0.05f;
	}
	draw->AddLine(ToScreen(ca), ToScreen(cb), colour, thickness);
}

void Marker(ImDrawList* draw, const Fvector& p, ImU32 colour, const char* label)
{
	Fvector4 c;
	if (!Clip(p, c))
		return;
	const ImVec2 s = ToScreen(c);
	draw->AddCircleFilled(s, 6.f, colour);
	if (label)
		draw->AddText(ImVec2(s.x + 9.f, s.y - 7.f), colour, label);
}

const char* ShortName(const char* name)
{
	const char* slash = strrchr(name, '\\');
	return slash ? slash + 1 : name;
}
} // namespace

void Draw()
{
	// Only a switch check when disabled. No snapshot copies or retained rendering buffers.
	static SteamAudio::DebugSnapshot s;
	static u32 copied = 0;
	if (!SteamAudio::DebugActive())
	{
		if (copied || s.valid)
			SteamAudio::GetDebugSnapshot(s);
		copied = 0;
		return;
	}
	if (!copied || Device.dwTimeGlobal - copied >= 200)
	{
		SteamAudio::GetDebugSnapshot(s);
		copied = Device.dwTimeGlobal;
	}
	if (s.valid)
	{
		auto* world = ImGui::GetBackgroundDrawList();
		for (const auto& hop : s.segments)
			Line(world, hop.from, hop.to, hop.occluded ? kHopBlocked : kHopOpen, 1.f);
	}
	ImGui::SetNextWindowPos(ImVec2(std::max(10.f, float(Device.dwWidth) - 490.f), 60.f), ImGuiCond_Always);
	ImGui::SetNextWindowSize(ImVec2(470.f, std::min(670.f, float(Device.dwHeight) - 80.f)), ImGuiCond_Always);
	ImGui::SetNextWindowBgAlpha(.9f);
	const auto flags =
		ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoResize;
	if (ImGui::Begin("Live acoustic map", nullptr, flags))
	{
		ImGui::SetWindowFontScale(Device.dwHeight < 600 ? .8f : 1.f);
		if (!s.valid)
			ImGui::TextUnformatted("Waiting for audio simulation / scene.");
		else
		{
			ImGui::TextUnformatted("World lines: SDK validation hops, ALL sources.");
			ImGui::TextUnformatted("Green = open; red = blocked. Not confirmed audible paths.");
			ImGui::Text("Sources: %u | validation hops: %u", unsigned(s.voices.size()), unsigned(s.segments.size()));
			auto* world = ImGui::GetBackgroundDrawList();
			for (const auto& voice : s.voices)
			{
				Marker(world, voice.source, kSource, ShortName(voice.name));
				ImGui::Separator();
				ImGui::TextUnformatted(ShortName(voice.name));
				ImGui::Text("Visibility %.2f | transmission %.2f %.2f %.2f", voice.occlusion, voice.transmission[0], voice.transmission[1],
					voice.transmission[2]);
				ImGui::Text("Paths %s | own reflections %s", voice.pathing ? "enabled" : "none",
					!voice.reflections_known	? "busy"
						: voice.own_reflections ? "ready"
												: "none");
			}
		}
	}
	ImGui::End();
}
} // namespace SteamAudioDebug
