#include "stdafx.h"
#pragma hdrstop

#include "steam_audio_internal.h"
#include "steam_audio_cache.h"
#include "audio_cache_decompress.h"

// Baked level data: the SAB1 cache, its identity, loading, and the pathing region the listener is in.
namespace SteamAudio
{
// What else the baked data depends on: a change to any of it makes the file another level's.
u64 ConfigHash()
{
	return SteamAudioBakeIdentity::ConfigHash(g_config.materials, g_config.skip, g_config.bake, g_config.quality);
}

u64 CoarseConfigHash()
{
	return SteamAudioBakeIdentity::CoarseConfigHash(g_config.materials, g_config.skip, g_config.bake, g_config.quality, g_config.coarse);
}

void BakedPath(string_path& path, LPCSTR level)
{
	string_path name;
	xr_sprintf(name, "steam_audio_cache\\%s.bin", level);
	FS.update_path(path, "$app_data_root$", name);
}

namespace
{
constexpr u32 kBakedVersion = AudioCacheDecompress::kContainerVersion; // the baked level file's format

// ---- The file: a header with the hashes, then each region's probes and packed batch, then the reverb's, then a
// CRC of everything before it.
using BakedHeader = SteamAudioCache::Header;
using Cursor = SteamAudioCache::Cursor;

// The level's file, mapped: the batches decode straight from it, and only while one is read. The shipped file comes
// through the engine's file system, which maps a loose file too.
struct BakedFile
{
	HANDLE file = INVALID_HANDLE_VALUE;
	HANDLE mapping = nullptr;
	IReader* shipped = nullptr;
	const u8* bytes = nullptr;
	size_t length = 0;
	const u8* data() const { return bytes; }
	size_t size() const { return length; }
	void Close()
	{
		if (shipped)
			FS.r_close(shipped);
		else if (bytes)
			UnmapViewOfFile(bytes);
		if (mapping)
			CloseHandle(mapping);
		if (file != INVALID_HANDLE_VALUE)
			CloseHandle(file);
		file = INVALID_HANDLE_VALUE;
		mapping = nullptr;
		bytes = nullptr;
		length = 0;
	}
	~BakedFile() { Close(); }
};

bool MapFile(BakedFile& f, LPCSTR path)
{
	f.file = CreateFile(path, GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
	LARGE_INTEGER size{};
	if (f.file == INVALID_HANDLE_VALUE || !GetFileSizeEx(f.file, &size) || size.QuadPart <= 0)
		return false;
	f.mapping = CreateFileMapping(f.file, nullptr, PAGE_READONLY, 0, 0, nullptr);
	if (f.mapping)
		f.bytes = static_cast<const u8*>(MapViewOfFile(f.mapping, FILE_MAP_READ, 0, 0, 0));
	f.length = f.bytes ? size_t(size.QuadPart) : 0;
	return f.bytes != nullptr;
}

// The current level's file: a matching rebuild (appdata), else the shipped one (gamedata\steam_audio), checked against
// the scene the game built. Null when neither matches; `found` tells a file for other geometry or settings from none.
u32 StoredCrc(const BakedFile& f)
{
	u32 crc = 0;
	if (f.size() >= sizeof(crc))
		std::memcpy(&crc, f.data() + f.size() - sizeof(crc), sizeof(crc));
	return crc;
}

// The level load (known_crc 0) checks the whole file's CRC; a region load takes the same file again, recognised by the
// CRC it stores, without computing it.
LPCSTR OpenBaked(BakedFile& f, const xr_string& level, u64 geometry, u64 config, bool& found, u32 known_crc)
{
	found = false;
	const auto valid = [&]
	{
		found = found || f.size() > 0;
		return SteamAudioCache::Matches(
				   f, kBakedVersion, STEAMAUDIO_VERSION, geometry, config, [](const u8* bytes, u32 size) { return crc32(bytes, size); },
				   !known_crc) &&
			(!known_crc || StoredCrc(f) == known_crc);
	};
	string_path path;
	BakedPath(path, level.c_str());
	if (MapFile(f, path) && valid())
		return "appdata";
	f.Close();
	string_path shipped;
	xr_sprintf(shipped, "steam_audio\\%s.bin", level.c_str());
	// An unreadable shipped file is no data, not a crash.
	if (FS.exist("$game_data$", shipped) && (f.shipped = FS.r_open("$game_data$", shipped)) != nullptr)
	{
		f.bytes = static_cast<const u8*>(f.shipped->pointer());
		f.length = size_t(f.shipped->length());
		if (valid())
			return "gamedata";
	}
	f.Close();
	return nullptr;
}

// Each region's record, probe spheres, route batch and reverb batch in file order, while `each` returns true. False on a
// malformed file or when `each` stopped.
template <class Each>
bool ForEachRegion(const BakedFile& f, Each each)
{
	BakedHeader h;
	memcpy(&h, f.data(), sizeof(h));
	Cursor c{ f.data() + sizeof(BakedHeader), f.data() + f.size() - 4 };
	xr_vector<IPLSphere> spheres, reverb_spheres;
	for (u32 i = 0; i < h.regions; ++i)
	{
		SteamAudioBakeIdentity::RegionRecord record;
		u32 raw, reverb_raw;
		Cursor packed, reverb;
		if (!c.Get(record) || !SteamAudioCache::ReadBatch(c, spheres, raw, packed) ||
			!SteamAudioCache::ReadReverb(c, reverb_spheres, reverb_raw, reverb) || !each(i, record, spheres, raw, packed, reverb_raw, reverb))
			return false;
	}
	return true;
}

// A batch decoded and loaded. One the simulator looks up through must then be committed (its probe tree; lookups
// through an uncommitted batch fault); a source of reverb copies need not.
bool GetBatch(u32 raw, const Cursor& packed, IPLProbeBatch& batch)
{
	xr_vector<u8> data(raw);
	if (AudioCacheDecompress::Decode(data.data(), raw, packed.p, u32(packed.Remaining())) != raw)
		return false;
	IPLSerializedObjectSettings ss{ data.data(), data.size() };
	IPLSerializedObject object = nullptr;
	if (IPL_STATUS_SUCCESS != api.iplSerializedObjectCreate(g_context, &ss, &object))
		return false;
	const bool ok = IPL_STATUS_SUCCESS == api.iplProbeBatchLoad(g_context, object, &batch);
	api.iplSerializedObjectRelease(&object);
	return ok;
}

// The coarse path layer, <level>.coarse.bin beside the regions' file: one region, its batch loaded now. A state for
// the log.
xr_string LoadCoarse(Baked& out)
{
	BakedFile file;
	bool found;
	if (!OpenBaked(file, out.level + ".coarse", out.geometry, CoarseConfigHash(), found, 0))
		return found ? "coarse layer is for other geometry or settings" : "no coarse layer";
	Region& c = out.coarse;
	const bool ok = ForEachRegion(file,
		[&](u32 region_index, const SteamAudioBakeIdentity::RegionRecord&, xr_vector<IPLSphere>& spheres, u32 raw, const Cursor& packed, u32, const Cursor&)
		{
			if (region_index != 0)
				return false;
			c.spheres.swap(spheres);
			c.grid.Build(c.spheres);
			if (c.batch)
				api.iplProbeBatchRelease(&c.batch);
			if (!GetBatch(raw, packed, c.batch))
				return false;
			api.iplProbeBatchCommit(c.batch);
			return true;
		});
	if (!ok || !c.batch)
	{
		if (c.batch)
			api.iplProbeBatchRelease(&c.batch);
		out.coarse = Region{};
		return "coarse layer unreadable";
	}
	string64 state;
	xr_sprintf(state, "coarse probes=%d", int(c.spheres.size()));
	return state;
}

// The level's regions: their cores and probes, no batch yet (LoadRegion brings the listener's), and the coarse layer.
// Its own thread.
void LoadBaked(Baked& out)
{
	const Clock::time_point start = Clock::now();
	const float memory_before = ProcessMemoryMB();
	const xr_string coarse = LoadCoarse(out);
	BakedFile file;
	bool found;
	LPCSTR from = OpenBaked(file, out.level, out.geometry, out.config, found, 0);
	if (!from)
	{
		out.state = found ? "baked data is for other geometry or settings" : "no baked data";
		return;
	}
	out.crc = StoredCrc(file);
	int probes = 0;
	xr_vector<SteamAudioBakeIdentity::RegionRecord> records;
	const auto blob = [&file](u32 raw, const Cursor& packed) { return BakedBlob{ u64(packed.p - file.data()), raw, u32(packed.Remaining()) }; };
	bool ok = ForEachRegion(file,
		[&](u32, const SteamAudioBakeIdentity::RegionRecord& record, xr_vector<IPLSphere>& spheres, u32 raw, const Cursor& packed,
			u32 reverb_raw, const Cursor& reverb)
		{
			records.push_back(record);
			Region r;
			r.core_min = { record.x0, record.z0 };
			r.core_max = { record.x1, record.z1 };
			r.overlap = record.overlap;
			r.spheres.swap(spheres);
			r.grid.Build(r.spheres);
			r.route = blob(raw, packed);
			r.reverb = blob(reverb_raw, reverb);
			probes += int(r.spheres.size());
			out.regions.push_back(std::move(r));
			return true;
		});
	if (ok)
	{
		xr_vector<xr_vector<IPLSphere>> spheres;
		for (const Region& r : out.regions)
			spheres.push_back(r.spheres);
		xr_vector<xr_vector<SteamAudioBakeIdentity::Home>> homes;
		ok = SteamAudioBakeIdentity::FindHomes(records, spheres, homes);
		for (size_t i = 0; ok && i < homes.size(); ++i)
		{
			for (const SteamAudioBakeIdentity::Home& home : homes[i])
				ok = ok && out.regions[home.region].reverb.raw; // a home without reverb: a malformed file
			out.regions[i].homes.swap(homes[i]);
		}
	}
	if (!ok)
	{
		out.regions.clear();
		out.state = "baked data unreadable";
		return;
	}
	string256 state;
	xr_sprintf(state, "baked data from %s: regions=%d probes=%d %s file_mb=%.0f memory_mb=%.0f->%.0f ms=%.0f", from,
		int(out.regions.size()), probes, coarse.c_str(), file.size() / 1048576.f, memory_before, ProcessMemoryMB(), MsSince(start));
	out.state = state;
}

// One region's batch from the same file (O(1) seek using offsets recorded by LoadBaked): its paths, and the room reverb
// of every probe copied in from its home's reverb batch. Its own thread.
IPLProbeBatch LoadRegion(const xr_string& level, u64 geometry, u64 config, u32 crc, const BakedBlob& route,
	const xr_vector<SteamAudioBakeIdentity::Home>& homes, const xr_vector<BakedBlob>& reverbs)
{
	BakedFile file;
	bool found;
	const auto get = [&file](const BakedBlob& b, IPLProbeBatch& batch)
	{
		return b.raw && b.offset + b.bytes <= file.size() && GetBatch(b.raw, Cursor{ file.data() + b.offset, file.data() + b.offset + b.bytes }, batch);
	};
	IPLProbeBatch batch = nullptr;
	if (!OpenBaked(file, level, geometry, config, found, crc) || !get(route, batch))
		return batch;
	if (api.iplProbeBatchGetNumProbes(batch) != int(homes.size()))
	{
		api.iplProbeBatchRelease(&batch);
		return nullptr;
	}
	api.iplProbeBatchCommit(batch);
	IPLBakedDataIdentifier reverb{ IPL_BAKEDDATATYPE_REFLECTIONS, IPL_BAKEDDATAVARIATION_REVERB, {} };
	xr_vector<u8> copied;
	copied.resize(homes.size(), 0);
	for (size_t first = 0; first < homes.size(); ++first)
	{
		if (copied[first])
			continue;
		// one home region at a time: its reverb batch decoded once, every probe of ours it holds copied
		const u32 source_region = homes[first].region;
		IPLProbeBatch source = nullptr;
		if (source_region >= reverbs.size() || !get(reverbs[source_region], source))
		{
			api.iplProbeBatchRelease(&batch);
			return nullptr;
		}
		// the copy does nothing for a probe or layer that is not there: check both first
		const int stored = api.iplProbeBatchGetDataSize(source, &reverb) > 0 ? api.iplProbeBatchGetNumProbes(source) : 0;
		for (size_t k = first; k < homes.size(); ++k)
			if (!copied[k] && homes[k].region == source_region)
			{
				if (int(homes[k].index) >= stored)
				{
					api.iplProbeBatchRelease(&source);
					api.iplProbeBatchRelease(&batch);
					return nullptr;
				}
				api.iplProbeBatchCopyBakedProbe(batch, int(k), source, int(homes[k].index), &reverb);
				copied[k] = 1;
			}
		api.iplProbeBatchRelease(&source);
	}
	return batch;
}

void StartRegionLoad(int index)
{
	g_scene.loading_region = index;
	g_scene.load_done = false;
	g_scene.load_running = true;
	const Baked& b = g_scene.baked;
	const Region& r = b.regions[index];
	xr_vector<BakedBlob> reverbs;
	for (const Region& each : b.regions)
		reverbs.push_back(each.reverb);
	g_scene.load = std::thread(
		[level = b.level, geometry = b.geometry, config = b.config, crc = b.crc, route = r.route, homes = r.homes, reverbs = std::move(reverbs)]
		{
			SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
			g_scene.loading_batch = LoadRegion(level, geometry, config, crc, route, homes, reverbs);
			g_scene.load_done = true;
		});
}

// The region load's batch replaces the one in the simulator. The old one goes before the commit: every source's inputs
// are set again before the next run, and Steam Audio keeps a batch alive while a source's inputs still hold it.
void InstallRegion(bool& commit)
{
	auto& regions = g_scene.baked.regions;
	const int index = std::exchange(g_scene.loading_region, -1);
	IPLProbeBatch batch = std::exchange(g_scene.loading_batch, nullptr);
	if (!batch)
	{
		// A file being rewritten or locked is gone for a moment: the resident region keeps serving as far as it reaches.
		Msg("! [STEAM-AUDIO] baked region %d unreadable; region %d stays", index, g_scene.resident);
		g_scene.failed = index;
		return;
	}
	if (index != g_scene.wanted)
	{
		api.iplProbeBatchRelease(&batch); // the listener has moved on: the next load brings the region it is in now
		return;
	}
	if (g_scene.resident >= 0)
	{
		api.iplSimulatorRemoveProbeBatch(g_scene.simulator, regions[g_scene.resident].batch);
		api.iplProbeBatchRelease(&regions[g_scene.resident].batch);
	}
	regions[index].batch = batch;
	api.iplSimulatorAddProbeBatch(g_scene.simulator, batch);
	commit = true;
	g_scene.resident = index;
	g_regions = int(regions.size());
	Msg("[STEAM-AUDIO] baked region %d of %d in: probes=%d memory_mb=%.0f", index, int(regions.size()), int(regions[index].spheres.size()),
		ProcessMemoryMB());
}

// The region the listener is in: kept until the listener is kRegionHold outside its core, so the edge between two
// does not switch back and forth.
constexpr float kRegionHold = 10.f;
} // namespace

// Steam Audio looks pathing data up by type and variation with a zero endpoint sphere (path_simulator.cpp), and
// the sphere is part of the key: a baked sphere is never found.
IPLBakedDataIdentifier PathingIdentifier()
{
	IPLBakedDataIdentifier id{};
	id.type = IPL_BAKEDDATATYPE_PATHING;
	id.variation = IPL_BAKEDDATAVARIATION_DYNAMIC;
	return id;
}

// The room reverb: the response with source and listener together at each probe.
IPLBakedDataIdentifier ReverbIdentifier()
{
	IPLBakedDataIdentifier id{};
	id.type = IPL_BAKEDDATATYPE_REFLECTIONS;
	id.variation = IPL_BAKEDDATAVARIATION_REVERB;
	return id;
}

void ReleaseBaked(Baked& b)
{
	for (Region& r : b.regions)
		if (r.batch)
			api.iplProbeBatchRelease(&r.batch);
	b.regions.clear();
	if (b.coarse.batch)
		api.iplProbeBatchRelease(&b.coarse.batch);
}

// Out of the simulator (committed by the caller) and released.
void DropBaked()
{
	if (g_scene.resident >= 0 && g_scene.simulator)
		api.iplSimulatorRemoveProbeBatch(g_scene.simulator, g_scene.baked.regions[g_scene.resident].batch);
	if (g_scene.baked.coarse.batch && g_scene.simulator)
		api.iplSimulatorRemoveProbeBatch(g_scene.simulator, g_scene.baked.coarse.batch);
	ReleaseBaked(g_scene.baked);
	g_scene.region = g_scene.wanted = g_scene.resident = g_scene.failed = -1;
	g_regions = 0;
}

void StartLoad()
{
	string_path folder;
	FS.update_path(folder, "$level$", "");
	xr_string level = folder;
	while (!level.empty() && (level.back() == '\\' || level.back() == '/'))
		level.pop_back();
	const size_t slash = level.find_last_of("\\/");
	if (slash != xr_string::npos)
		level = level.substr(slash + 1);
	g_scene.loading = Baked{};
	g_scene.loading.level = level;
	g_scene.loading.geometry = g_scene.geometry_hash;
	g_scene.loading.config = ConfigHash();
	g_scene.loading_region = -1;
	g_scene.load_done = false;
	g_scene.load_running = true;
	g_scene.load = std::thread(
		[]
		{
			SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
			RefreshSettings();
			LoadBaked(g_scene.loading);
			g_scene.loading.state = g_scene.loading.level + ": " + g_scene.loading.state;
			g_scene.load_done = true;
		});
}

void JoinLoad()
{
	if (g_scene.load.joinable())
		g_scene.load.join();
	if (g_scene.load_running)
		ReleaseBaked(g_scene.loading);
	if (g_scene.loading_batch)
		api.iplProbeBatchRelease(&g_scene.loading_batch);
	g_scene.loading_region = -1;
	g_scene.load_running = false;
	g_scene.load_done = false;
}

bool InRegion(const Region& r, const IPLVector3& p, float margin)
{
	const Fvector q = FromSteam(p);
	return q.x >= r.core_min.x - margin && q.x <= r.core_max.x + margin && q.z >= r.core_min.y - margin && q.z <= r.core_max.y + margin;
}

// Only the listener's region is in the simulator: Steam Audio's pathing data grows with the square of a batch's probes,
// and paths and the room reverb are only ever looked up there. Another region loads on the load thread when the
// listener enters it.
void UpdateBaked(const IPLVector3& listener, bool& commit)
{
	++g_scene.tick;
	if (g_scene.load_running && g_scene.load_done)
	{
		g_scene.load.join();
		g_scene.load_running = false;
		if (g_scene.loading_region >= 0)
			InstallRegion(commit);
		else
		{
			g_scene.baked = std::move(g_scene.loading);
			g_scene.loading = Baked{};
			if (g_scene.baked.coarse.batch)
			{
				api.iplSimulatorAddProbeBatch(g_scene.simulator, g_scene.baked.coarse.batch);
				commit = true;
			}
			// A level without a file is ordinary (bake it to get paths); a file that no longer matches is worth a warning.
			if (g_scene.baked.regions.empty())
				Msg("%s[STEAM-AUDIO] %s: %s, the room reverb traced (-steam_audio_bake rebuilds it)",
					strstr(g_scene.baked.state.c_str(), "other geometry") ? "! " : "", g_scene.baked.state.c_str(),
					g_scene.baked.coarse.batch ? "coarse paths only" : "no pathing");
			else
				Msg("[STEAM-AUDIO] %s", g_scene.baked.state.c_str());
		}
	}
	const auto& regions = g_scene.baked.regions;
	int& wanted = g_scene.wanted;
	if (wanted < 0 || !InRegion(regions[wanted], listener, kRegionHold))
	{
		wanted = -1;
		g_scene.failed = -1;
		for (size_t i = 0; i < regions.size(); ++i)
			if (InRegion(regions[i], listener, 0.f))
			{
				wanted = int(i);
				break;
			}
	}
	if (wanted >= 0 && wanted != g_scene.resident && wanted != g_scene.failed && !g_scene.load_running)
		StartRegionLoad(wanted);
	// While the wanted region loads, the one in the simulator serves as far as its probes reach (overlap past its core).
	const int resident = g_scene.resident;
	g_scene.region =
		resident >= 0 && (resident == wanted || (wanted >= 0 && InRegion(regions[resident], listener, regions[resident].overlap)))
		? resident
		: -1;
}

// The listener stands within a baked probe (the room reverb is looked up there).
bool ReverbCovered(const IPLVector3& p)
{
	if (g_scene.resident < 0)
		return false;
	const Region& r = g_scene.baked.regions[g_scene.resident];
	return r.grid.Any(r.spheres, p, [&p](const IPLSphere& s) { return Distance(s.center, p) <= s.radius; });
}
} // namespace SteamAudio
