#pragma once
// Opt-in diagnostic mode. No effect unless the launcher exports BODYCAM_AUDIO_TEST_TEXTURES=1.
#ifdef USE_DX11
#include "audio_test_textures_policy.h"
#include "texture_file.h"
#include "../../xrCore/stream_reader.h"
#include <mutex>
#include <string>

namespace AudioTestTextures
{
inline bool Enabled()
{
	static const bool enabled = []
	{
		char value[8] = {};
		return GetEnvironmentVariableA("BODYCAM_AUDIO_TEST_TEXTURES", value, sizeof(value)) == 1 && value[0] == '1';
	}();
	return enabled;
}
struct Cache
{
	std::mutex lock;
	ID3D11Texture2D* textures[2][2] = {};
	ID3D11Device* device = nullptr; // non-owning; resources own device references
	unsigned replaced = 0, kept = 0, unsupported = 0, fallback_bumps = 0, archive_headers = 0;
	unsigned long long skipped_bytes = 0;
};
inline Cache& State()
{
	static Cache cache;
	return cache;
}
inline void Report(const Cache& c)
{
	Msg("[AUDIO-TEST-TEXTURES] replaced=%u kept=%u unsupported=%u skipped_dds_bytes=%llu "
		"shared_surfaces_max=4 fallback_bumps=%u archive_headers=%u",
		c.replaced, c.kept, c.unsupported, c.skipped_bytes, c.fallback_bumps, c.archive_headers);
}
inline ID3DBaseTexture* TryLoad(LPCSTR name, u32& size)
{
	if (!Enabled())
		return nullptr;
	Cache& c = State();
	std::lock_guard<std::mutex> guard(c.lock);
	if (!c.device)
	{
		c.device = HW.pDevice;
		Msg("[AUDIO-TEST-TEXTURES] enabled: DDS world payloads replaced; UI/data/unsupported textures retained");
	}
	R_ASSERT(c.device == HW.pDevice);
	std::string key(name);
	for (char& ch : key)
	{
		if (ch == '\\')
			ch = '/';
		if (ch >= 'A' && ch <= 'Z')
			ch += 'a' - 'A';
	}
	if (AudioTestTexturesPolicy::KeepName(key))
	{
		++c.kept;
		return nullptr;
	}
	string_path path;
	// The regular loader substitutes a flat default for missing or disabled bump maps.
	// Share our diagnostic normal instead of allocating that fallback for every name.
	const bool bump = key.find("_bump") != std::string::npos;
	const bool fallback_bump = bump && texture_bump_replaced(path, name);
	CLocatorAPI::file file = {};
	const bool found = !fallback_bump && texture_file(path, name) && FS.file_info(path, file);
	auto shape = AudioTestTexturesPolicy::Shape::Flat;
	if (!fallback_bump)
	{
		if (!found)
		{
			++c.unsupported;
			return nullptr;
		}
		unsigned char header[148] = {};
		u32 count = 0;
		if (file.vfs != 0xffffffff && file.size_real != file.size_compressed)
		{
			// The normal texture loader already decompresses this payload. Read
			// its header, then release it without creating a full GPU texture.
			IReader* reader = FS.r_open(path);
			if (!reader)
			{
				++c.unsupported;
				return nullptr;
			}
			count = reader->length() < sizeof(header) ? reader->length() : u32(sizeof(header));
			reader->r(header, count);
			FS.r_close(reader);
			++c.archive_headers;
		}
		else
		{
			CStreamReader* stream = FS.rs_open(nullptr, path);
			if (!stream)
			{
				++c.unsupported;
				return nullptr;
			}
			count = stream->length() < sizeof(header) ? stream->length() : u32(sizeof(header));
			stream->r(header, count);
			FS.r_close(stream);
		}
		shape = AudioTestTexturesPolicy::Classify(header, count);
	}
	if (shape == AudioTestTexturesPolicy::Shape::Keep)
	{
		++c.kept;
		return nullptr;
	}
	const unsigned cube = shape == AudioTestTexturesPolicy::Shape::Cube ? 1 : 0;
	ID3D11Texture2D*& texture = c.textures[cube][bump ? 1 : 0];
	if (!texture)
	{
		const u32 pixel = bump ? 0x80ff8080u : 0xff808080u;
		D3D11_TEXTURE2D_DESC desc = {};
		desc.Width = desc.Height = desc.MipLevels = 1;
		desc.ArraySize = cube ? 6 : 1;
		desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
		desc.SampleDesc.Count = 1;
		desc.Usage = D3D11_USAGE_IMMUTABLE;
		desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
		desc.MiscFlags = cube ? D3D11_RESOURCE_MISC_TEXTURECUBE : 0;
		D3D11_SUBRESOURCE_DATA data[6] = {};
		for (auto& face : data)
		{
			face.pSysMem = &pixel;
			face.SysMemPitch = 4;
		}
		R_CHK(HW.pDevice->CreateTexture2D(&desc, data, &texture));
	}
	texture->AddRef(); // same ownership contract as texture_load
	size = 0; // shared allocation: don't count it again for every texture name
	++c.replaced;
	c.skipped_bytes += file.size_real;
	c.fallback_bumps += fallback_bump;
	if (c.replaced <= 3 || c.replaced % 512 == 0)
		Report(c);
	return texture;
}
inline void Destroy()
{
	if (!Enabled())
		return;
	Cache& c = State();
	std::lock_guard<std::mutex> guard(c.lock);
	if (c.device)
		Report(c);
	for (auto& shape : c.textures)
		for (auto& texture : shape)
			_RELEASE(texture);
	c.device = nullptr;
	c.replaced = c.kept = c.unsupported = c.fallback_bumps = c.archive_headers = 0;
	c.skipped_bytes = 0;
}
}
#endif
