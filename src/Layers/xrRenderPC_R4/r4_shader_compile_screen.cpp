#include "stdafx.h"
#include <process.h>
#include <chrono>
#include "../../xrEngine/x_ray.h"
#include "r4_shader_compile_screen.h"
#include "r4_shader_warmup.h"
#include "../../xrEngine/GameFont.h"
#include "../../xrEngine/imgui_base.h"
#include <imgui.h>
#include <backends/imgui_impl_dx11.h>

// Drawn with Dear ImGui's DX11 backend on a context of its own: its two shaders are tiny and compile in milliseconds,
// unlike the game's, which may be the ones compiling. Text uses the game's own font atlases (fonts.ltx), the background
// a loading-screen picture: textures/ui/ui_shader_compile.dds when a mod provides one, else a random intro\intro_*.

namespace
{
u32 compiled = 0;
string256 current_shader{};
std::chrono::steady_clock::time_point last_draw{};
std::chrono::steady_clock::time_point shown{};

// before the application exists (boot), with the swap chain up
bool active() { return !pApp && HW.m_pSwapChain && HW.secret_pBaseRT; }

struct Image
{
	ID3D11ShaderResourceView* view = nullptr;
	float width = 0, height = 0;
};

Image load_image(LPCSTR name)
{
	Image image;
	u32 size = 0;
	ID3DBaseTexture* texture = RImplementation.texture_load(name, size, false);
	if (!texture)
		return image;
	D3D11_TEXTURE2D_DESC desc{};
	static_cast<ID3D11Texture2D*>(texture)->GetDesc(&desc);
	if (SUCCEEDED(HW.pDevice->CreateShaderResourceView(texture, nullptr, &image.view)))
		image.width = float(desc.Width), image.height = float(desc.Height);
	texture->Release();
	return image;
}

// a game font: its atlas and each byte's texel rectangle (x, y, width), read as CGameFont::Initialize reads them
struct Font
{
	Image atlas;
	float height = 0;
	Fvector coords[0x100]{};

	void load(LPCSTR section)
	{
		if (!pSettings->section_exist(section))
			return;
		string_path texture, ini_name;
		xr_strcpy(texture, GetFontTextureName(section));
		if (strext(texture))
			*strext(texture) = 0;
		if (!FS.exist(ini_name, "$game_textures$", texture, ".ini"))
			return;
		CInifile* ini = CInifile::Create(ini_name);
		const bool multibyte = ini->section_exist("mb_symbol_coords");
		LPCSTR coords_section = multibyte ? "mb_symbol_coords" : "symbol_coords";
		if (ini->section_exist(coords_section))
		{
			height = ini->r_float(coords_section, "height");
			for (u32 i = 0x20; i < 0x80; ++i)
			{
				string16 key;
				xr_sprintf(key, multibyte ? "%05d" : "%03d", i);
				if (!ini->line_exist(coords_section, key))
					continue;
				const Fvector v = ini->r_fvector3(coords_section, key);
				coords[i].set(v.x, v.y, v.z - v.x + (multibyte ? 1 : 0));
			}
		}
		CInifile::Destroy(ini);
		if (height > 0)
			atlas = load_image(texture);
	}
	bool ready() const { return atlas.view != nullptr; }

	// the width of text at a size in pixels
	float width(LPCSTR text, float size) const
	{
		float x = 0;
		for (LPCSTR c = text; *c; ++c)
			x += (u8(*c) == ' ' ? height * .3f : coords[u8(*c)].z) * size / height;
		return x;
	}
	void draw(ImDrawList* list, ImVec2 at, LPCSTR text, float size, ImU32 colour) const
	{
		const float scale = size / height;
		for (LPCSTR c = text; *c; ++c)
		{
			const Fvector& g = coords[u8(*c)];
			if (u8(*c) != ' ' && g.z > 0)
				list->AddImage(ImTextureID(atlas.view), at, ImVec2(at.x + g.z * scale, at.y + size),
					ImVec2(g.x / atlas.width, g.y / atlas.height), ImVec2((g.x + g.z) / atlas.width, (g.y + height) / atlas.height), colour);
			at.x += (u8(*c) == ' ' ? height * .3f : g.z) * scale;
		}
	}
};

struct Screen
{
	bool opened = false;
	ImGuiContext* context = nullptr;
	Image background;
	Font title, text;
} screen;

void open()
{
	// the engine's ImGui context (same module, its allocator) stays current outside the screen's own calls
	ImGuiContext* previous = ImGui::GetCurrentContext();
	screen.context = ImGui::CreateContext();
	ImGui::SetCurrentContext(screen.context);
	ImGui::GetIO().IniFilename = nullptr;
	ImGui::GetIO().LogFilename = nullptr;
	// the engine's ImGui font: the fallback text, and the atlas' white pixel the shapes use
	int font_size = 0;
	const char* font_data = GetCustomCompressedFontDataTTF(&font_size);
	ImGui::GetIO().Fonts->AddFontFromMemoryCompressedTTF(font_data, font_size, 32.f);
	const bool built = ImGui::GetIO().Fonts->Build();
	const bool ready = built && ImGui_ImplDX11_Init(HW.pDevice, HW.pContext) && ImGui_ImplDX11_CreateDeviceObjects();
	if (!ready)
	{
		Msg("! [SHADER-COMPILE-SCREEN] ImGui unavailable (font atlas %s): a plain screen instead", built ? "built" : "failed");
		if (ImGui::GetIO().BackendRendererUserData)
			ImGui_ImplDX11_Shutdown();
		ImGui::DestroyContext(screen.context);
		screen.context = nullptr;
	}
	ImGui::SetCurrentContext(previous);
	screen.opened = true;
	if (!ready)
		return;

	string_path file;
	if (FS.exist(file, "$game_textures$", "ui\\ui_shader_compile", ".dds"))
		screen.background = load_image("ui\\ui_shader_compile");
	else if (FS.exist(file, "$game_textures$", "intro\\"))
	{
		FS_FileSet pictures;
		FS.file_list(pictures, file, FS_ListFiles, "intro_*.dds");
		if (!pictures.empty())
		{
			auto picture = pictures.begin();
			std::advance(picture, ::Random.randI(int(pictures.size())));
			string_path name;
			strconcat(sizeof(name), name, "intro\\", picture->name.c_str());
			if (strext(name))
				*strext(name) = 0;
			screen.background = load_image(name);
		}
	}
	screen.title.load("ui_font_graff_50");
	screen.text.load("ui_font_letterica18_russian");
	shown = std::chrono::steady_clock::now();
}

// text in a game font, or ImGui's own when the font is missing
void draw_text(ImDrawList* list, const Font& font, ImVec2 at, LPCSTR text, float size, ImU32 col, bool right = false)
{
	const float width = font.ready() ? font.width(text, size) : ImGui::GetFont()->CalcTextSizeA(size, FLT_MAX, 0, text).x;
	if (right)
		at.x -= width;
	if (font.ready())
		font.draw(list, at, text, size, col);
	else
		list->AddText(ImGui::GetFont(), size, at, col, text);
}

// GAMMA's palette: the logo's green, the menu's off-white text (240) and its cream highlight text (color_defs ui_6)
constexpr float green[3] = { .47f, .85f, .36f }, white[3] = { .94f, .94f, .94f }, cream[3] = { .94f, .85f, .71f };
constexpr float black[3] = { 0, 0, 0 }, dimmed[3] = { .55f, .55f, .55f }, glint_colour[3] = { .85f, 1, .8f };
ImU32 colour(const float (&rgb)[3], float a) { return ImGui::ColorConvertFloat4ToU32(ImVec4(rgb[0], rgb[1], rgb[2], a)); }

// the screen at an opacity: its own frame while compiling (cleared and presented here), or over the engine's frame,
// fading into it
void compose(float opacity, bool own_frame)
{
	if (!screen.opened)
		open();
	ID3D11RenderTargetView* target = HW.secret_pBaseRT;
	if (!screen.context)
	{
		if (!own_frame)
			return;
		const float clear[4] = { 0, 0, 0, 1 };
		HW.pContext->ClearRenderTargetView(target, clear);
		HW.m_pSwapChain->Present(0, 0);
		return;
	}
	ID3D11Resource* resource = nullptr;
	target->GetResource(&resource);
	D3D11_TEXTURE2D_DESC desc{};
	static_cast<ID3D11Texture2D*>(resource)->GetDesc(&desc);
	resource->Release();
	const float w = float(desc.Width), h = float(desc.Height);
	const float t = std::chrono::duration<float>(std::chrono::steady_clock::now() - shown).count();
	const float fade = _min(t / .5f, 1.f) * opacity;

	ImGuiContext* previous = ImGui::GetCurrentContext();
	ImGui::SetCurrentContext(screen.context);
	ImGui::GetIO().DisplaySize = ImVec2(w, h);
	ImGui::GetIO().DeltaTime = 1.f / 30;
	ImGui_ImplDX11_NewFrame();
	ImGui::NewFrame();
	ImDrawList* list = ImGui::GetBackgroundDrawList();
	list->AddRectFilled(ImVec2(0, 0), ImVec2(w, h), colour(black, fade));

	// the picture fills the screen (cropped to its aspect) and drifts in slowly; darker towards the bottom
	if (screen.background.view)
	{
		const float picture = screen.background.width / screen.background.height, aspect = w / h;
		ImVec2 uv0(0, 0), uv1(1, 1);
		if (picture > aspect)
			uv0.x = (1 - aspect / picture) / 2, uv1.x = 1 - uv0.x;
		else
			uv0.y = (1 - picture / aspect) / 2, uv1.y = 1 - uv0.y;
		const float zoom = .04f * (1 - 1 / (1 + t * .05f)); // eases towards 4% over minutes
		const ImVec2 size(uv1.x - uv0.x, uv1.y - uv0.y);
		uv0 = ImVec2(uv0.x + size.x * zoom / 2, uv0.y + size.y * zoom / 2);
		uv1 = ImVec2(uv1.x - size.x * zoom / 2, uv1.y - size.y * zoom / 2);
		list->AddImage(ImTextureID(screen.background.view), ImVec2(0, 0), ImVec2(w, h), uv0, uv1, colour(dimmed, fade));
	}
	list->AddRectFilledMultiColor(ImVec2(0, h * .45f), ImVec2(w, h), colour(black, 0), colour(black, 0), colour(black, .9f * fade),
		colour(black, .9f * fade));

	// progress: done of all when the warm-up knows its jobs, else the running count and a sweeping highlight
	u32 done = 0, total = 0;
	const bool known = shader_warmup_progress(done, total);
	const float share = known ? _min(float(done) / float(total), 1.f) : 0.f;

	const float margin = h * .07f, left = margin * 1.2f, right = w - margin * 1.2f, bar_y = h - margin, bar_h = _max(3.f, h / 360);
	const ImU32 accent = colour(green, fade), light = colour(white, fade), dim = colour(cream, .7f * fade);

	// a slow pulse on the title, a spinning arc beside it
	const float title_size = h * .052f, pulse = .85f + .15f * std::sin(t * 2.2f);
	draw_text(list, screen.title, ImVec2(left, bar_y - h * .2f), "COMPILING SHADERS", title_size, colour(white, fade * pulse));
	const ImVec2 spin(left - title_size * .55f, bar_y - h * .2f + title_size * .5f);
	list->PathArcTo(spin, title_size * .22f, t * 4.f, t * 4.f + 4.2f, 24);
	list->PathStroke(accent, 0, _max(2.f, h / 400));

	draw_text(list, screen.text, ImVec2(left, bar_y - h * .2f + title_size * 1.25f),
		"Shaders compile once and are kept for later starts.", h * .024f, dim);

	string32 count;
	if (known)
		xr_sprintf(count, "%u / %u", done, total);
	else
		xr_sprintf(count, "%u", compiled);
	draw_text(list, screen.text, ImVec2(left, bar_y - h * .045f), count, h * .026f, colour(cream, fade));
	if (known)
	{
		string16 percent;
		xr_sprintf(percent, "%u%%", u32(share * 100));
		draw_text(list, screen.title, ImVec2(right, bar_y - h * .075f), percent, h * .06f, light, true);
	}

	// the bar: track, fill with a soft glow, a light sweeping along the fill (or the whole track when the total is unknown)
	list->AddRectFilled(ImVec2(left, bar_y), ImVec2(right, bar_y + bar_h), colour(white, .12f * fade), bar_h);
	const float fill = left + (right - left) * share;
	if (known && fill > left)
	{
		for (int i = 3; i >= 1; --i)
			list->AddRectFilled(ImVec2(left, bar_y - bar_h * i), ImVec2(fill, bar_y + bar_h * (i + 1)), colour(green, .07f * fade), bar_h * (i + 1));
		list->AddRectFilled(ImVec2(left, bar_y), ImVec2(fill, bar_y + bar_h), accent, bar_h);
	}
	const float sweep_end = known ? fill : right, span = sweep_end - left;
	if (span > 0)
	{
		const float glint = span * .18f, at = left - glint + std::fmod(t * .45f, 1.f) * (span + glint);
		const float a = _max(at, left), b = _min(at + glint, sweep_end), mid = (a + b) / 2;
		if (b > a)
		{
			const ImU32 clear = colour(glint_colour, 0), bright = colour(glint_colour, .7f * fade);
			list->AddRectFilledMultiColor(ImVec2(a, bar_y), ImVec2(mid, bar_y + bar_h), clear, bright, bright, clear);
			list->AddRectFilledMultiColor(ImVec2(mid, bar_y), ImVec2(b, bar_y + bar_h), bright, clear, clear, bright);
		}
	}
	if (current_shader[0])
	{
		list->PushClipRect(ImVec2(left, bar_y), ImVec2(right, h), true);
		draw_text(list, screen.text, ImVec2(left, bar_y + bar_h + h * .018f), current_shader, h * .020f, dim);
		list->PopClipRect();
	}

	ImGui::Render();
	const float clear[4] = { 0, 0, 0, 1 };
	if (own_frame)
		HW.pContext->ClearRenderTargetView(target, clear);
	ID3D11RenderTargetView* bound = nullptr;
	ID3D11DepthStencilView* depth = nullptr;
	HW.pContext->OMGetRenderTargets(1, &bound, &depth);
	HW.pContext->OMSetRenderTargets(1, &target, nullptr);
	ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData()); // restores the pipeline state it changes, except the target
	HW.pContext->OMSetRenderTargets(1, &bound, depth);
	if (bound)
		bound->Release();
	if (depth)
		depth->Release();
	ImGui::SetCurrentContext(previous);
	if (own_frame)
		HW.m_pSwapChain->Present(0, 0);
}

unsigned __stdcall compile_worker(void* compile)
{
	auto& job = *static_cast<std::pair<const std::function<HRESULT()>*, HRESULT>*>(compile);
	job.second = (*job.first)();
	return 0;
}
} // namespace

void shader_compile_screen_wait(HANDLE event, LPCSTR shader)
{
	if (!active())
	{
		WaitForSingleObject(event, INFINITE);
		return;
	}
	if (shader && shader[0])
		std::snprintf(current_shader, sizeof(current_shader), "%s", shader);
	bool quit = false;
	int quit_code = 0;
	while (MsgWaitForMultipleObjects(1, &event, FALSE, 33, QS_ALLINPUT) != WAIT_OBJECT_0)
	{
		// window messages as the main loop would handle them, except input, which nothing reads yet (no TranslateMessage:
		// the imgui character handler is not set up)
		MSG msg;
		while (!quit && PeekMessage(&msg, nullptr, 0, 0, PM_REMOVE))
		{
			if (msg.message == WM_QUIT)
			{
				quit = true;
				quit_code = int(msg.wParam);
			}
			else if (!(msg.message >= WM_KEYFIRST && msg.message <= WM_KEYLAST) && !(msg.message >= WM_MOUSEFIRST && msg.message <= WM_MOUSELAST))
				DispatchMessage(&msg);
		}
		const auto now = std::chrono::steady_clock::now();
		if (now - last_draw >= std::chrono::milliseconds(33))
		{
			last_draw = now;
			compose(1, true);
		}
	}
	if (quit)
		PostQuitMessage(quit_code); // for the main loop
}

HRESULT shader_compile_screen_run(const std::function<HRESULT()>& compile, LPCSTR shader)
{
	if (!active())
		return compile();
	if (!screen.opened)
		open(); // its file reads stay off the compile thread, whose includer reads the file system too
	std::pair<const std::function<HRESULT()>*, HRESULT> job{ &compile, E_FAIL };
	// a deep stack for the compiler's recursion on the large lens shaders, as the warm-up's workers have
	const uintptr_t thread = _beginthreadex(nullptr, 16 << 20, compile_worker, &job, STACK_SIZE_PARAM_IS_A_RESERVATION, nullptr);
	if (!thread)
		return compile();
	shader_compile_screen_wait(reinterpret_cast<HANDLE>(thread), shader);
	CloseHandle(reinterpret_cast<HANDLE>(thread));
	++compiled;
	return job.second;
}

void shader_compile_screen_close()
{
	current_shader[0] = 0;
	if (!screen.context)
	{
		screen = {};
		return;
	}
	ImGuiContext* previous = ImGui::GetCurrentContext();
	ImGui::SetCurrentContext(screen.context);
	ImGui_ImplDX11_Shutdown();
	ImGui::DestroyContext(screen.context);
	ImGui::SetCurrentContext(previous == screen.context ? nullptr : previous);
	for (Image* image : { &screen.background, &screen.title.atlas, &screen.text.atlas })
		if (image->view)
			image->view->Release();
	screen = {};
}

void shader_compile_screen_fade()
{
	if (!screen.context || !pApp)
		return;
	// by presented frames, each at most a 30th of a second: a long frame (the menu loading) cannot skip the fade
	static float faded = 0;
	static auto last = std::chrono::steady_clock::now();
	const auto now = std::chrono::steady_clock::now();
	if (faded > 0)
		faded += _min(std::chrono::duration<float>(now - last).count(), 1.f / 30);
	else
		faded = 1e-3f;
	last = now;
	const float duration = .6f;
	if (faded >= duration)
	{
		shader_compile_screen_close();
		return;
	}
	const float x = 1 - faded / duration;
	compose(x * x * (3 - 2 * x), false); // smoothstep
}
