#include "stdafx.h"
#include "ShaderSourceCRC.h"
#include "perf_slow_event.h"
#include <memory>

namespace
{
struct source_work
{
	u64 opens = 0, bytes = 0;
};
thread_local source_work* active_source_work = nullptr;
void addShaderSourceCrc32(const void* sourceData, u32 sourceSize, LPCSTR shaderPath, u32& crc);

IReader* openShaderInclude(LPCSTR shaderPath, LPCSTR includeName)
{
	string_path includePath;
	strconcat(sizeof(includePath), includePath, shaderPath ? shaderPath : "", includeName);

	IReader* reader = FS.r_open("$game_shaders$", includePath);
	if (reader)
		return reader;

	return FS.r_open("$game_shaders$", includeName);
}

bool getIncludeName(LPCSTR sourceLine, string_path& includeName)
{
	string4096 line;
	xr_strcpy(line, sourceLine);
	_Trim(line);

	if (!line[0] || line[0] != '#' || !strstr(line, "#include"))
		return false;

	if (!_GetItem(line, 1, includeName, '"'))
		return false;

	xr_strlwr(includeName);
	return true;
}

// Include bytes are read once per process instead of re-opening every shader's include tree through the VFS.
// The CRC covers the same bytes in the same order. A missing include is remembered too.
struct include_cache
{
	xrCriticalSection lock;
	xr_map<xr_string, std::shared_ptr<const xr_vector<u8>>> files;
};

include_cache& shader_includes()
{
	static include_cache cache;
	return cache;
}

std::shared_ptr<const xr_vector<u8>> includeBytes(LPCSTR shaderPath, LPCSTR includeName)
{
	xr_string key = xr_string(shaderPath ? shaderPath : "") + "|" + includeName;
	include_cache& cache = shader_includes();
	{
		xrCriticalSectionGuard guard(cache.lock);
		auto it = cache.files.find(key);
		if (it != cache.files.end())
			return it->second;
	}
	if (active_source_work)
		++active_source_work->opens;
	std::shared_ptr<const xr_vector<u8>> bytes;
	if (IReader* reader = openShaderInclude(shaderPath, includeName))
	{
		const u8* data = static_cast<const u8*>(reader->pointer());
		auto copy = std::make_shared<xr_vector<u8>>();
		copy->assign(data, data + reader->length());
		bytes = copy;
		FS.r_close(reader);
	}
	xrCriticalSectionGuard guard(cache.lock);
	return cache.files.emplace(key, bytes).first->second;
}

void addIncludedShaderCrc32(LPCSTR shaderPath, LPCSTR includeName, u32& crc)
{
    const std::shared_ptr<const xr_vector<u8>> bytes = includeBytes(shaderPath, includeName);
    if (!bytes)
    {
        Msg("! Shader source CRC: can't find include '%s', skipping it for cache validation", includeName);
        return;
    }

    addShaderSourceCrc32(bytes->data(), u32(bytes->size()), shaderPath, crc);
}

void parseShaderIncludes(const char* sourceData, u32 sourceSize, LPCSTR shaderPath, u32& crc)
{
	const char* cursor = sourceData;
	const char* const sourceEnd = sourceData + sourceSize;

	while (cursor < sourceEnd)
	{
		const char* const lineBegin = cursor;
		while (cursor < sourceEnd && *cursor != '\r' && *cursor != '\n')
			++cursor;

		const size_t lineLength = cursor - lineBegin;

		while (cursor < sourceEnd && (*cursor == '\r' || *cursor == '\n'))
			++cursor;

		if (lineLength >= sizeof(string4096))
			continue;

		string4096 line;
		CopyMemory(line, lineBegin, lineLength);
		line[lineLength] = 0;

		string_path includeName;
		if (getIncludeName(line, includeName))
			addIncludedShaderCrc32(shaderPath, includeName, crc);
	}
}

void addShaderSourceCrc32(const void* sourceData, u32 sourceSize, LPCSTR shaderPath, u32& crc)
{
	if (active_source_work)
		active_source_work->bytes += sourceSize;
	crc = crc32(sourceData, sourceSize, crc);
	parseShaderIncludes(static_cast<const char*>(sourceData), sourceSize, shaderPath, crc);
}
} // namespace

void resetShaderSourceIncludes()
{
	include_cache& cache = shader_includes();
	xrCriticalSectionGuard guard(cache.lock);
	cache.files.clear();
}

u32 getShaderSourceCrc32(const void* sourceData, u32 sourceSize, LPCSTR shaderPath)
{
	const bool trace = perf_capture::enabled();
	CTimer timer;
	if (trace)
		timer.Start();
	source_work work;
	source_work* previous = active_source_work;
	active_source_work = trace ? &work : nullptr;
	u32 crc = 0;
	addShaderSourceCrc32(sourceData, sourceSize, shaderPath, crc);
	active_source_work = previous;
	if (trace)
	{
		const float ms = timer.GetElapsed_ms_f();
		if (ms >= 5.f)
			Msg("[PERF-SHADER-CRC] async=%u thread=%u ms=%.6f opens=%llu bytes=%llu crc=%08x", timeGetTime(), GetCurrentThreadId(), ms,
				work.opens, work.bytes, crc);
	}
	return crc;
}
