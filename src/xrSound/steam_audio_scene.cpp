#include "stdafx.h"
#pragma hdrstop

#include "steam_audio_internal.h"

// The acoustic scene: the level geometry, its materials, and the doors, vehicles and bodies placed in it.
namespace SteamAudio
{
Scene g_scene;

// Doors, gates and vehicles (SetDynamicBoxes): each an instance of a unit box sub-scene of its material, transformed to the
// object, in the simulator's scene. Synced on the simulation thread between runs, at most kDynamicHz, and committed
// once per change.
std::mutex g_boxes_mutex;
xr_vector<DynamicBox> g_boxes;
xr_vector<DynamicInstance> g_dynamic;
constexpr float kDynamicNear = 40.f; // a door or vehicle change this near a source or the listener re-traces its reflections
u32 g_acoustic_revision = 0; // bumped by each door or vehicle change (simulation thread)
namespace
{
// Where the latest door and vehicle changes were, by revision (simulation thread).
constexpr u32 kChangesKept = 64;
IPLVector3 g_changes[kChangesKept];
void NoteChange(const IPLMatrix4x4& m)
{
	++g_acoustic_revision;
	g_changes[g_acoustic_revision % kChangesKept] = IPLVector3{ m.elements[0][3], m.elements[1][3], m.elements[2][3] };
}
} // namespace

// A door or vehicle changed near the source or the listener since that revision. Simulation thread.
bool ChangedNear(u32 since, const IPLVector3& source, const IPLVector3& listener)
{
	if (g_acoustic_revision - since > kChangesKept)
		return true; // more changes than are kept: where they were is unknown
	for (u32 r = since + 1; r != g_acoustic_revision + 1; ++r)
	{
		const IPLVector3& at = g_changes[r % kChangesKept];
		if (Distance(at, source) < kDynamicNear || Distance(at, listener) < kDynamicNear)
			return true;
	}
	return false;
}

namespace
{
struct GeometryCopy
{
	xr_vector<IPLVector3> vertices;
	xr_vector<IPLTriangle> triangles;
	xr_vector<IPLint32> material_indices;
	int skipped = 0;
	u64 hash = 0;
};

// The acoustic mesh of a level's collision model: passable triangles and skipped materials left out. The game's scene
// and the offline baker build the same mesh. Its hash covers every vertex, triangle and material: the baked data's identity.
void CopyGeometryArrays(const Fvector* verts, int vcount, const CDB::TRI* tris, int tcount, GeometryCopy& out)
{
	SteamAudioBakeIdentity::BuildMesh(verts, size_t(vcount), tris, size_t(tcount), [](u32 material) { return MaterialIndex(u16(material)); }, out);
}

// The level collision model the game loaded.
bool CopyGeometry(GeometryCopy& out, u32& generation)
{
	std::shared_lock<std::shared_mutex> guard(g_geometry_mutex);
	generation = g_model_generation;
	if (!g_model)
		return false;
	g_model->syncronize(); // the level collision model loads asynchronously
	CopyGeometryArrays(g_model->get_verts(), g_model->get_verts_count(), g_model->get_tris(), g_model->get_tris_count(), out);
	return true;
}
// A unit box sub-scene per acoustic material in use, made when a box of it first comes (simulation thread).
xr_vector<IPLScene> g_box_scene;
xr_vector<IPLStaticMesh> g_box_mesh;

// SDK meshes hold weak parent references. Drop the scene's committed references
// while the parent is alive, then release our handle before releasing the scene.
// Also handles a scene whose mesh creation failed or was never added.
void ReleaseStaticScene(IPLScene& scene, IPLStaticMesh& mesh)
{
	if (mesh)
	{
		if (scene)
		{
			api.iplStaticMeshRemove(mesh, scene);
			api.iplSceneCommit(scene);
		}
		api.iplStaticMeshRelease(&mesh);
	}
	if (scene)
		api.iplSceneRelease(&scene);
}

IPLScene BoxScene(int material)
{
	static const IPLVector3 corners[8] = { { -.5f, -.5f, -.5f }, { .5f, -.5f, -.5f }, { .5f, .5f, -.5f }, { -.5f, .5f, -.5f },
		{ -.5f, -.5f, .5f }, { .5f, -.5f, .5f }, { .5f, .5f, .5f }, { -.5f, .5f, .5f } };
	static const IPLTriangle faces[12] = { { { 0, 2, 1 } }, { { 0, 3, 2 } }, { { 4, 5, 6 } }, { { 4, 6, 7 } }, { { 0, 1, 5 } },
		{ { 0, 5, 4 } }, { { 3, 7, 6 } }, { { 3, 6, 2 } }, { { 0, 4, 7 } }, { { 0, 7, 3 } }, { { 1, 2, 6 } }, { { 1, 6, 5 } } };
	static const IPLint32 indices[12] = {};
	const size_t k = size_t(material);
	if (k >= g_box_scene.size())
		g_box_scene.resize(g_config.materials.size(), nullptr), g_box_mesh.resize(g_config.materials.size(), nullptr);
	if (g_box_mesh[k])
		return g_box_scene[k];
	IPLSceneSettings ss{};
	ss.type = g_scene.type;
	ss.embreeDevice = g_scene.embree;
	if (!g_box_scene[k] && IPL_STATUS_SUCCESS != api.iplSceneCreate(g_context, &ss, &g_box_scene[k]))
		return nullptr;
	IPLMaterial acoustic = g_config.materials[k].material;
	IPLStaticMeshSettings ms{};
	ms.numVertices = 8;
	ms.numTriangles = 12;
	ms.numMaterials = 1;
	ms.vertices = const_cast<IPLVector3*>(corners);
	ms.triangles = const_cast<IPLTriangle*>(faces);
	ms.materialIndices = const_cast<IPLint32*>(indices);
	ms.materials = &acoustic;
	if (IPL_STATUS_SUCCESS != api.iplStaticMeshCreate(g_box_scene[k], &ms, &g_box_mesh[k]))
	{
		ReleaseStaticScene(g_box_scene[k], g_box_mesh[k]);
		return nullptr;
	}
	api.iplStaticMeshAdd(g_box_mesh[k], g_box_scene[k]);
	api.iplSceneCommit(g_box_scene[k]);
	return g_box_scene[k];
}

// The unit box onto the object's bounds, in Steam Audio's coordinates (z flipped): its axes are the transform's rows
// scaled by the bounds, its centre the transformed bounds centre. The z flip on both sides negates the elements where
// exactly one of row and column is z.
IPLMatrix4x4 BoxTransform(const DynamicBox& b)
{
	Fvector size, centre, origin;
	b.bounds.getsize(size);
	b.bounds.getcenter(centre);
	b.xform.transform_tiny(origin, centre);
	const Fvector* axes[3] = { &b.xform.i, &b.xform.j, &b.xform.k };
	const float scale[3] = { size.x, size.y, size.z };
	IPLMatrix4x4 m{};
	for (int c = 0; c < 3; ++c)
		for (int r = 0; r < 3; ++r)
		{
			const float e = (&axes[c]->x)[r] * std::max(scale[c], 0.05f);
			m.elements[r][c] = (r == 2) != (c == 2) ? -e : e;
		}
	m.elements[0][3] = origin.x;
	m.elements[1][3] = origin.y;
	m.elements[2][3] = -origin.z;
	m.elements[3][3] = 1.f;
	return m;
}

// Moved by more than 2 cm, turned by more than 1 degree, or resized by more than 2 cm along an axis.
bool Moved(const IPLMatrix4x4& a, const IPLMatrix4x4& b)
{
	const auto column = [](const IPLMatrix4x4& m, int c)
	{
		return IPLVector3{ m.elements[0][c], m.elements[1][c], m.elements[2][c] };
	};
	if (Distance(column(a, 3), column(b, 3)) > 0.02f)
		return true;
	for (int c = 0; c < 3; ++c)
	{
		const IPLVector3 u = column(a, c);
		const IPLVector3 v = column(b, c);
		const float lu = Distance(u, IPLVector3{});
		const float lv = Distance(v, IPLVector3{});
		if (std::abs(lu - lv) > 0.02f)
			return true;
		if (lu > 1e-4f && lv > 1e-4f && (u.x * v.x + u.y * v.y + u.z * v.z) / (lu * lv) < 0.99985f)
			return true;
	}
	return false;
}

constexpr float kDynamicHz = 10.f;

// parent_changed includes the level instance queued for removal by teardown.
// All instance removals share one parent commit, before any subscene is released.
void ReleaseDynamicGeometry(bool parent_changed)
{
	for (DynamicInstance& d : g_dynamic)
		if (g_scene.scene && d.mesh)
		{
			api.iplInstancedMeshRemove(d.mesh, g_scene.scene);
			parent_changed = true;
		}
	if (g_scene.scene && parent_changed)
		api.iplSceneCommit(g_scene.scene);
	for (DynamicInstance& d : g_dynamic)
		if (d.mesh)
			api.iplInstancedMeshRelease(&d.mesh);
	g_dynamic.clear();
	for (size_t k = 0; k < g_box_scene.size(); ++k)
		ReleaseStaticScene(g_box_scene[k], g_box_mesh[k]);
	g_box_scene.clear();
	g_box_mesh.clear();
	g_stats.dynamic = 0;
}
} // namespace

// The acoustic material of a game material: -1 left out (passable, or in skip_materials), else its index in
// g_config.materials. Resolved once each, lock-free on the hot path.
int MaterialIndex(u16 material)
{
	if (!g_resolver)
		return 0;
	struct MaterialCache
	{
		std::array<std::atomic<int8_t>, 1u << 16> slots;
		MaterialCache()
		{
			for (auto& slot : slots)
				slot.store(-2, std::memory_order_relaxed);
		}
	};
	static MaterialCache resolved;
	const int8_t cached = resolved.slots[material].load(std::memory_order_acquire);
	if (cached != -2)
		return int(cached);
	int m = 0;
	MaterialInfo info;
	if (g_resolver(material, info) && info.name)
	{
		string256 name;
		xr_strcpy(name, info.name);
		xr_strlwr(name);
		LoadConfig();
		m = SteamAudioBakeIdentity::AcousticMaterial(name, info.passable, g_config.materials, g_config.skip);
	}
	resolved.slots[material].store(int8_t(m), std::memory_order_release);
	return m;
}

// An acoustic material by its [steam_audio_materials] key, "default" (0) when the table has none.
int MaterialIndexByKey(LPCSTR key)
{
	for (size_t k = 0; k < g_config.materials.size(); ++k)
		if (g_config.materials[k].key == key)
			return int(k);
	return 0;
}

// A body's own sounds (its voice, its weapon) start inside its box: simulated from just past the box's face towards
// the listener (its front without one), with the occlusion sphere clear of it; its footsteps, just outside it, from
// where their line to the listener leaves it. So its own body never occludes them,
// whichever way it faces the listener. Any thread.
Fvector OutsideOwnBody(const void* object, const Fvector& p)
{
	if (!object)
		return p;
	Fvector listener;
	bool heard;
	{
		std::lock_guard<std::mutex> guard(g_listener_mutex);
		heard = g_listener_valid;
		listener = FromSteam(g_listener.origin);
	}
	std::lock_guard<std::mutex> guard(g_boxes_mutex);
	for (const DynamicBox& b : g_boxes)
	{
		if (b.object != object || !b.body)
			continue;
		Fvector local;
		b.inv_xform.transform_tiny(local, p);
		const float margin = std::min(std::clamp(Cfg().occlusion_radius, 0.1f, 4.f), 0.25f);
		if (!b.bounds.contains(local))
		{
			// Outside it, as a foot striding ahead of the box is, but its line to the listener may still cross it:
			// simulated from where that line leaves the box.
			if (!heard)
				return p;
			Fvector ear, dir;
			b.inv_xform.transform_tiny(ear, listener);
			dir.sub(ear, local);
			float enter = 0.f, leave = 1.f;
			for (int i = 0; i < 3; ++i)
			{
				if (_abs(dir[i]) < EPS_S)
				{
					if (local[i] < b.bounds.min[i] || local[i] > b.bounds.max[i])
						return p;
					continue;
				}
				float t0 = (b.bounds.min[i] - local[i]) / dir[i], t1 = (b.bounds.max[i] - local[i]) / dir[i];
				if (t0 > t1)
					std::swap(t0, t1);
				enter = std::max(enter, t0), leave = std::min(leave, t1);
			}
			const float length = dir.magnitude();
			if (enter > leave || leave >= 1.f || length < EPS_S || enter * p.distance_to(listener) > 0.75f)
				return p; // clear of it, the listener is inside it, or the sound is far behind the body
			local.mad(dir, std::min(leave + margin / length, 1.f));
			Fvector out;
			b.xform.transform_tiny(out, local);
			return out;
		}
		Fvector centre, half, toward = { 0.f, 0.f, 1.f };
		b.bounds.get_CD(centre, half);
		if (heard)
			b.inv_xform.transform_tiny(toward, listener), toward.sub(centre);
		// The face the listener is beyond: the axis where it lies furthest out in box half-sizes.
		int axis = 0;
		for (int i = 1; i < 3; ++i)
			if (_abs(toward[i]) * half[axis] > _abs(toward[axis]) * half[i])
				axis = i;
		local[axis] = toward[axis] >= 0.f ? b.bounds.max[axis] + margin : b.bounds.min[axis] - margin;
		Fvector out;
		b.xform.transform_tiny(out, local);
		return out;
	}
	return p;
}

void SyncDynamicGeometry()
{
	if (!g_scene.scene)
		return;
	static Clock::time_point last;
	if (MsSince(last) < 1000.f / kDynamicHz)
		return;
	last = Clock::now();
	// Simulation thread only: the lists keep their storage.
	static xr_vector<DynamicBox> boxes;
	{
		std::lock_guard<std::mutex> guard(g_boxes_mutex);
		boxes = g_boxes;
	}
	if (boxes.empty() && g_dynamic.empty())
		return;
	const int flesh = MaterialIndexByKey("flesh");
	bool changed = false;
	static xr_vector<bool> seen;
	seen.assign(g_dynamic.size(), false);
	for (const DynamicBox& b : boxes)
	{
		const int material = b.body ? flesh : b.material;
		if (material < 0 || size_t(material) >= g_config.materials.size())
			continue; // left out of the acoustic geometry, as the level's triangles of it are
		const IPLMatrix4x4 m = BoxTransform(b);
		auto it = std::find_if(g_dynamic.begin(), g_dynamic.end(), [&b, material](const DynamicInstance& d)
			{ return d.object == b.object && d.part == b.part && d.material == material && d.body == b.body; });
		if (it != g_dynamic.end())
		{
			seen[it - g_dynamic.begin()] = true;
			if (Moved(m, it->transform))
			{
				api.iplInstancedMeshUpdateTransform(it->mesh, g_scene.scene, m);
				it->Place(m);
				changed = true;
				if (!b.body) // bodies move all the time: no re-trace for them
					NoteChange(m);
			}
			continue;
		}
		IPLInstancedMeshSettings is{};
		is.subScene = BoxScene(material);
		if (!is.subScene)
			continue;
		is.transform = m;
		DynamicInstance d;
		if (IPL_STATUS_SUCCESS != api.iplInstancedMeshCreate(g_scene.scene, &is, &d.mesh))
			continue;
		api.iplInstancedMeshAdd(d.mesh, g_scene.scene);
		d.object = b.object;
		d.part = b.part;
		d.material = material;
		d.body = b.body;
		d.Place(m);
		g_dynamic.push_back(d);
		seen.push_back(true);
		changed = true;
		if (!b.body)
			NoteChange(m);
	}
	static xr_vector<IPLInstancedMesh> removed;
	removed.clear();
	for (size_t i = g_dynamic.size(); i-- > 0;)
		if (!seen[i])
		{
			if (!g_dynamic[i].body)
				NoteChange(g_dynamic[i].transform);
			api.iplInstancedMeshRemove(g_dynamic[i].mesh, g_scene.scene);
			removed.push_back(g_dynamic[i].mesh);
			g_dynamic.erase(g_dynamic.begin() + i);
			changed = true;
		}
	if (changed)
	{
		const Clock::time_point start = Clock::now();
		api.iplSceneCommit(g_scene.scene);
		for (IPLInstancedMesh& mesh : removed)
			api.iplInstancedMeshRelease(&mesh);
		const float ms = MsSince(start);
		AtomicMax(g_stats.scene_commit_ms, ms);
		if (Cfg().stats && ms > 10.f)
			Msg("[STEAM-AUDIO] scene commit ms=%.1f instances=%d", ms, int(g_dynamic.size()));
	}
	g_stats.dynamic = int(g_dynamic.size());
}

void TeardownScene()
{
	// Only the simulation thread calls this, between synchronous SDK runs (also
	// on BuildScene failure and thread exit). Stop publishing readiness and join
	// the probe loader before touching its context or the scene's batches.
	g_scene_ready = false;
	JoinLoad();
	for (auto& sim : g_scene.sources)
	{
		IPLSource source = nullptr;
		{
			std::lock_guard<std::mutex> guard(sim->lock);
			source = sim->source;
			sim->source = nullptr;
			sim->pathing = false;
			sim->direct_valid = false;
			sim->direct_simulated = false;
			sim->reflections_ready = false;
			sim->path_valid = false;
			// The old level's local results go with it.
			sim->echoes = 0;
			sim->echoes_found = false;
			sim->thick_valid = false;
			for (float& g : sim->outdoor)
				g = 1.f;
		}
		if (source)
		{
			api.iplSourceRemove(source, g_scene.simulator);
			api.iplSourceRelease(&source);
		}
	}
	// Voices that outlive the level keep their records: the next scene gives them new sources. The old room reverb
	// goes; the next scene makes its own.
	for (auto& sim : g_scene.sources)
		if (sim->listener_reverb)
			sim->released = true;
	DropBaked();
	// Releasing the simulator drops its source, probe and scene references.
	// No simulator may retain geometry when we start removing it below.
	if (g_scene.simulator)
		api.iplSimulatorRelease(&g_scene.simulator);
	g_scene.reflection_listener_valid = false;
	if (g_scene.level_instance && g_scene.scene)
		api.iplInstancedMeshRemove(g_scene.level_instance, g_scene.scene);
	ReleaseDynamicGeometry(g_scene.level_instance != nullptr);
	if (g_scene.level_instance)
		api.iplInstancedMeshRelease(&g_scene.level_instance);
	if (g_scene.scene)
		api.iplSceneRelease(&g_scene.scene);
	ReleaseStaticScene(g_scene.level_scene, g_scene.mesh);
	if (g_scene.embree)
		api.iplEmbreeDeviceRelease(&g_scene.embree);
}

void BuildScene()
{
	const Clock::time_point start = Clock::now();
	const float memory_before = ProcessMemoryMB();
	GeometryCopy geometry;
	u32 generation = 0;
	if (!CopyGeometry(geometry, generation) || generation != g_scene.generation || geometry.triangles.empty())
	{
		g_scene.attempted = generation == g_scene.generation;
		return;
	}
	g_scene.geometry_hash = geometry.hash;

	IPLEmbreeDeviceSettings es{};
	if (IPL_STATUS_SUCCESS == api.iplEmbreeDeviceCreate(g_context, &es, &g_scene.embree))
		g_scene.type = IPL_SCENETYPE_EMBREE;
	else
		g_scene.type = IPL_SCENETYPE_DEFAULT;
	IPLSceneSettings ss{};
	ss.type = g_scene.type;
	ss.embreeDevice = g_scene.embree;
	if (IPL_STATUS_SUCCESS != api.iplSceneCreate(g_context, &ss, &g_scene.level_scene) ||
		IPL_STATUS_SUCCESS != api.iplSceneCreate(g_context, &ss, &g_scene.scene))
	{
		Msg("! [STEAM-AUDIO] scene creation failed");
		TeardownScene();
		return;
	}
	xr_vector<IPLMaterial> materials;
	for (const AcousticMaterial& m : g_config.materials)
		materials.push_back(m.material);
	IPLStaticMeshSettings ms{};
	ms.numVertices = int(geometry.vertices.size());
	ms.numTriangles = int(geometry.triangles.size());
	ms.numMaterials = int(materials.size());
	ms.vertices = geometry.vertices.data();
	ms.triangles = geometry.triangles.data();
	ms.materialIndices = geometry.material_indices.data();
	ms.materials = materials.data();
	if (IPL_STATUS_SUCCESS != api.iplStaticMeshCreate(g_scene.level_scene, &ms, &g_scene.mesh))
	{
		Msg("! [STEAM-AUDIO] static mesh creation failed");
		TeardownScene();
		return;
	}
	api.iplStaticMeshAdd(g_scene.mesh, g_scene.level_scene);
	api.iplSceneCommit(g_scene.level_scene);
	IPLInstancedMeshSettings level{};
	level.subScene = g_scene.level_scene;
	for (int i = 0; i < 4; ++i)
		level.transform.elements[i][i] = 1.f;
	if (IPL_STATUS_SUCCESS != api.iplInstancedMeshCreate(g_scene.scene, &level, &g_scene.level_instance))
	{
		Msg("! [STEAM-AUDIO] level instance creation failed");
		TeardownScene();
		return;
	}
	api.iplInstancedMeshAdd(g_scene.level_instance, g_scene.scene);
	api.iplSceneCommit(g_scene.scene);

	IPLSimulationSettings sim{};
	sim.flags = IPLSimulationFlags(IPL_SIMULATIONFLAGS_DIRECT | IPL_SIMULATIONFLAGS_REFLECTIONS | IPL_SIMULATIONFLAGS_PATHING);
	sim.sceneType = g_scene.type;
	sim.reflectionType = IPL_REFLECTIONEFFECTTYPE_HYBRID;
	sim.maxNumOcclusionSamples = 32;
	sim.maxNumRays = kMaxRays;
	sim.numDiffuseSamples = 32;
	sim.maxDuration = kMaxDuration;
	sim.maxOrder = g_order;
	sim.maxNumSources = int(g_pool_all.size()) + kReflectionPool + 1; // the voices, the emitters and the room reverb
	sim.numThreads = 2; // 4 starved the audio workers in a firefight (12 threads: game, 4 audio, simulation)
	sim.numVisSamples = kVisSamples;
	sim.samplingRate = kRate;
	sim.frameSize = kFrame;
	if (IPL_STATUS_SUCCESS != api.iplSimulatorCreate(g_context, &sim, &g_scene.simulator))
	{
		Msg("! [STEAM-AUDIO] simulator creation failed");
		TeardownScene();
		return;
	}
	api.iplSimulatorSetScene(g_scene.simulator, g_scene.scene);
	api.iplSimulatorCommit(g_scene.simulator);
	// The room reverb's source, at the listener.
	{
		auto room = std::make_shared<SimShared>();
		room->listener_reverb = true;
		room->name = "room reverb";
		std::atomic_store(&g_room_sim, room);
		std::lock_guard<std::mutex> pending(g_pending_mutex);
		g_pending.push_back(room);
	}
	const int skipped = geometry.skipped;
	// Triangles per acoustic material: what the scene is made of (terrain, trunks, walls).
	xr_string made_of;
	{
		xr_vector<int> counts(g_config.materials.size(), 0);
		for (IPLint32 m : geometry.material_indices)
			if (m >= 0 && m < IPLint32(counts.size()))
				++counts[m];
		for (size_t i = 0; i < counts.size(); ++i)
			if (counts[i])
				made_of += " " + g_config.materials[i].key + "=" + xr_string(std::to_string(counts[i]).c_str());
	}
	geometry = GeometryCopy{};
	g_scene_ready = true;
	StartLoad();
	Msg("[STEAM-AUDIO] scene tris=%d skipped=%d verts=%d materials=%d ray_tracer=%s build_ms=%.0f memory_mb=%.0f->%.0f", ms.numTriangles,
		skipped, ms.numVertices, int(materials.size()), g_scene.type == IPL_SCENETYPE_EMBREE ? "embree" : "default", MsSince(start),
		memory_before, ProcessMemoryMB());
	Msg("[STEAM-AUDIO] scene materials:%s", made_of.c_str());
}
} // namespace SteamAudio
