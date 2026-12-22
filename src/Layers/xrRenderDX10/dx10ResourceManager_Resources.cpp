#include "stdafx.h"
#pragma hdrstop

#pragma warning(disable:4995)
#include <d3dx9.h>
#ifndef _EDITOR
#pragma comment( lib, "d3dx9.lib"		)
#include "../../xrEngine/render.h"
#endif
#pragma warning(default:4995)

#include <D3DX10Core.h>

#include "../xrRender/ResourceManager.h"
#include "../xrRender/tss.h"
#include "../xrRender/blenders/blender.h"
#include "../xrRender/blenders/blender_recorder.h"

#include "../xrRenderDX10/dx10BufferUtils.h"
#include "../xrRenderDX10/dx10ConstantBuffer.h"

#include "../xrRender/ShaderResourceTraits.h"
#include "../../xrCore/ShaderSourceCRC.h"
#include "../../xrEngine/shader_bus.h"

#ifdef USE_DX11
SHS* CResourceManager::_CreateHS(LPCSTR Name)
{
	return CreateShader<SHS>(Name);
}

void CResourceManager::_DeleteHS(const SHS* HS)
{
	DestroyShader(HS);
}

SDS* CResourceManager::_CreateDS(LPCSTR Name)
{
	return CreateShader<SDS>(Name);
}

void CResourceManager::_DeleteDS(const SDS* DS)
{
	DestroyShader(DS);
}

SCS* CResourceManager::_CreateCS(LPCSTR Name)
{
	return CreateShader<SCS>(Name);
}

void CResourceManager::_DeleteCS(const SCS* CS)
{
	DestroyShader(CS);
}
#endif	//	USE_DX10

void fix_texture_name(LPSTR fn);

template <class T>
BOOL reclaim(xr_vector<T*>& vec, const T* ptr)
{
	xr_vector<T*>::iterator it = vec.begin();
	xr_vector<T*>::iterator end = vec.end();
	for (; it != end; it++)
		if (*it == ptr)
		{
			vec.erase(it);
			return TRUE;
		}
	return FALSE;
}

//--------------------------------------------------------------------------------------------------------------
SState* CResourceManager::_CreateState(SimulatorStates& state_code)
{
	xrCriticalSectionGuard guard(creationGuard);

	// Search equal state-code 
	for (u32 it = 0; it < v_states.size(); it++)
	{
		SState* C = v_states[it];;
		SimulatorStates& base = C->state_code;
		if (base.equal(state_code)) return C;
	}

	// Create New
	v_states.push_back(xr_new<SState>());
	v_states.back()->dwFlags |= xr_resource_flagged::RF_REGISTERED;
#if defined(USE_DX10) || defined(USE_DX11)
	v_states.back()->state = ID3DState::Create(state_code);
#else	//	USE_DX10
	v_states.back()->state			= state_code.record();
#endif	//	USE_DX10
	v_states.back()->state_code = state_code;
	const bool blend = state_code.get_RS(D3DRS_ALPHABLENDENABLE, FALSE) != FALSE;
	const u32 dst = state_code.get_RS(D3DRS_DESTBLEND, D3DBLEND_ZERO);
	v_states.back()->bus_additive = blend && dst == D3DBLEND_ONE;
	const u32 src = state_code.get_RS(D3DRS_SRCBLEND, D3DBLEND_ONE);
	if (v_states.back()->bus_additive && src == D3DBLEND_ONE)
		v_states.back()->bus_add_source = SState::bus_add_one;
	else if (v_states.back()->bus_additive && src == D3DBLEND_SRCALPHA)
		v_states.back()->bus_add_source = SState::bus_add_alpha;
	v_states.back()->bus_alpha_blend = blend && dst == D3DBLEND_INVSRCALPHA;
	v_states.back()->bus_zwrite = state_code.get_RS(D3DRS_ZENABLE, TRUE) != FALSE
		&& state_code.get_RS(D3DRS_ZFUNC, D3DCMP_LESSEQUAL) != D3DCMP_ALWAYS
		&& state_code.get_RS(D3DRS_ZWRITEENABLE, TRUE) != FALSE;
	return v_states.back();
}

void CResourceManager::_DeleteState(const SState* state)
{
	if (0 == (state->dwFlags & xr_resource_flagged::RF_REGISTERED)) return;
	xrCriticalSectionGuard guard(creationGuard);
	if (reclaim(v_states, state)) return;
	Msg("! ERROR: Failed to find compiled stateblock");
}

bool bus_slot_fits(u32 slot);

// counts the engine bus textures a pass samples, so their targets live while the pass does
static void bus_count_pass_textures(const SPass* P, bool live)
{
	if (!P->constants._get())
		return;
	for (const ref_constant& C : P->constants->table)
		if (C->type == RC_dx10texture && 0 == strncmp(C->name.c_str(), "bus_engine_", 11) && bus_slot_fits(C->samp.index))
			ShaderBus::count_pass_texture(C->name.c_str(), live);
}

//--------------------------------------------------------------------------------------------------------------
SPass* CResourceManager::_CreatePass(const SPass& proto)
{
	xrCriticalSectionGuard guard(creationGuard);
	for (u32 it = 0; it < v_passes.size(); it++)
		if (v_passes[it]->equal(proto))
			return v_passes[it];

	SPass* P = xr_new<SPass>();
	P->dwFlags |= xr_resource_flagged::RF_REGISTERED;
	P->state = proto.state;
	P->ps = proto.ps;
	// _aref in the pixel shader title marks a pass that clips at def_aref
	P->bus_aref = proto.ps._get() && strstr(proto.ps->cName.c_str(), "_aref");
	P->vs = proto.vs;
	P->gs = proto.gs;
#ifdef USE_DX11
	P->hs = proto.hs;
	P->ds = proto.ds;
	P->cs = proto.cs;
#endif
	P->constants = proto.constants;
	P->T = proto.T;
#ifdef _EDITOR
	P->M						=	proto.M;
#endif
	P->C = proto.C;
	bus_count_pass_textures(P, true);

	v_passes.push_back(P);
	return v_passes.back();
}

void CResourceManager::_DeletePass(const SPass* P)
{
	if (0 == (P->dwFlags & xr_resource_flagged::RF_REGISTERED)) return;
	xrCriticalSectionGuard guard(creationGuard);
	if (reclaim(v_passes, P))
	{
		bus_count_pass_textures(P, false);
		return;
	}
	Msg("! ERROR: Failed to find compiled pass");
}

//--------------------------------------------------------------------------------------------------------------
// Compiles a vertex shader's source (its file, with any "(defines)") for a skinning mode into target, cached as name.
static HRESULT compile_vs(LPCSTR source, LPCSTR name, int skinning, SVS* target)
{
	string_path shName;
	{
		const char* pchr = strchr(source, '(');
		ptrdiff_t size = pchr ? pchr - source : xr_strlen(source);
		strncpy(shName, source, size);
		shName[size] = 0;
	}

	string_path cname;
	strconcat(sizeof(cname), cname, ::Render->getShaderPath(),/*source*/shName, ".vs");
	FS.update_path(cname, "$game_shaders$", cname);
	//		LPCSTR						target		= NULL;

	// duplicate and zero-terminate
	IReader* file = FS.r_open(cname);
	//	TODO: DX10: HACK: Implement all shaders. Remove this for PS
	if (!file)
	{
		string1024 tmp;
		xr_sprintf(tmp, "DX10: %s is missing. Replace with stub_default.vs", cname);
		Msg(tmp);
		strconcat(sizeof(cname), cname, ::Render->getShaderPath(), "stub_default", ".vs");
		FS.update_path(cname, "$game_shaders$", cname);
		file = FS.r_open(cname);
	}
	u32 const size = file->length();
	char* const data = (LPSTR)_alloca(size + 1);
	CopyMemory(data, file->pointer(), size);
	data[size] = 0;
	FS.r_close(file);

	// Select target
	LPCSTR c_target = "vs_2_0";
	LPCSTR c_entry = "main";
	if (HW.Caps.geometry_major >= 2) c_target = "vs_2_0";
	else c_target = "vs_1_1";

	if (strstr(data, "main_vs_1_1"))
	{
		c_target = "vs_1_1";
		c_entry = "main_vs_1_1";
	}
	if (strstr(data, "main_vs_2_0"))
	{
		c_target = "vs_2_0";
		c_entry = "main_vs_2_0";
	}

	return ::Render->shader_compile(name, (DWORD const*)data, size, c_entry, c_target, D3D10_SHADER_PACK_MATRIX_ROW_MAJOR, skinning,
	                                (void*&)target);
}

// Compiles a pixel shader's source (its file, with any "(defines)") for a skinning mode into target, cached as name.
static HRESULT compile_ps(LPCSTR source, LPCSTR name, int skinning, SPS* target)
{
	string_path shName;
	const char* pchr = strchr(source, '(');
	ptrdiff_t strSize = pchr ? pchr - source : xr_strlen(source);
	strncpy(shName, source, strSize);
	shName[strSize] = 0;

	// Open file
	string_path cname;
	strconcat(sizeof(cname), cname, ::Render->getShaderPath(),/*source*/shName, ".ps");
	FS.update_path(cname, "$game_shaders$", cname);

	// duplicate and zero-terminate
	IReader* file = FS.r_open(cname);
	//	TODO: DX10: HACK: Implement all shaders. Remove this for PS
	if (!file)
	{
		string1024 tmp;
		//	TODO: HACK: Test failure
		//Memory.mem_compact();
		xr_sprintf(tmp, "DX10: %s is missing. Replace with stub_default.ps", cname);
		Msg(tmp);
		strconcat(sizeof(cname), cname, ::Render->getShaderPath(), "stub_default", ".ps");
		FS.update_path(cname, "$game_shaders$", cname);
		file = FS.r_open(cname);
	}

	R_ASSERT2(file, cname);
	u32 const size = file->length();
	char* const data = (LPSTR)_alloca(size + 1);
	CopyMemory(data, file->pointer(), size);
	data[size] = 0;
	FS.r_close(file);

	// Select target
	LPCSTR c_target = "ps_2_0";
	LPCSTR c_entry = "main";
	if (strstr(data, "main_ps_1_1"))
	{
		c_target = "ps_1_1";
		c_entry = "main_ps_1_1";
	}
	if (strstr(data, "main_ps_1_2"))
	{
		c_target = "ps_1_2";
		c_entry = "main_ps_1_2";
	}
	if (strstr(data, "main_ps_1_3"))
	{
		c_target = "ps_1_3";
		c_entry = "main_ps_1_3";
	}
	if (strstr(data, "main_ps_1_4"))
	{
		c_target = "ps_1_4";
		c_entry = "main_ps_1_4";
	}
	if (strstr(data, "main_ps_2_0"))
	{
		c_target = "ps_2_0";
		c_entry = "main_ps_2_0";
	}

	return ::Render->shader_compile(name, (DWORD const*)data, size, c_entry, c_target, D3D10_SHADER_PACK_MATRIX_ROW_MAJOR, skinning,
	                                (void*&)target);
}

SVS* CResourceManager::_CreateVS(LPCSTR _name)
{  
	PROF_EVENT("CResourceManager::_CreateVS", PROF_CAT(Streaming));
	// compile under compileGuard only, so creationGuard users (render thread) don't wait for D3DCompile
	xrCriticalSectionGuard compile_guard(compileGuard);
	xr_string res_name = _name;

	const int m_skinning = Engine.External.GetSkinningMode();
	// SKIN_0 has a different vertex layout from SKIN_NONE (-1).
	if (m_skinning >= 0)
	{
		res_name += "_" + xr_string::ToString(m_skinning);
	}

	LPCSTR name = res_name.c_str();
	LPSTR N = LPSTR(name);
	{
		xrCriticalSectionGuard guard(creationGuard);
		map_VS::iterator I = m_vs.find(N);
		if (I != m_vs.end()) return I->second;
	}
	// registered once compiled; compileGuard keeps another creator of this name out meanwhile
	auto register_vs = [this](SVS* vs)
	{
		xrCriticalSectionGuard guard(creationGuard);
		vs->dwFlags |= xr_resource_flagged::RF_REGISTERED;
		m_vs.insert(mk_pair(*vs->cName, vs));
		return vs;
	};
	{
		SVS* _vs = xr_new<SVS>();
		_vs->skinning = m_skinning;
		_vs->set_name(name);
		//_vs->vs				= NULL;
		//_vs->signature		= NULL;
		if (0 == stricmp(_name, "null"))
		{
			return register_vs(_vs);
		}

		_vs->source = _name;
		HRESULT const _hr = compile_vs(_name, name, m_skinning, _vs);

		VERIFY(SUCCEEDED(_hr));

		CHECK_OR_EXIT(
			!FAILED(_hr),
			make_string("Shader compilation failed, check your log file for additional information.")
		);

		return register_vs(_vs);
	}
}

void CResourceManager::_DeleteVS(const SVS* vs)
{
	if (0 == (vs->dwFlags & xr_resource_flagged::RF_REGISTERED)) return;
	xrCriticalSectionGuard guard(creationGuard);
	LPSTR N = LPSTR(*vs->cName);
	map_VS::iterator I = m_vs.find(N);
	if (I != m_vs.end())
	{
		m_vs.erase(I);
		extern xrCriticalSection g_input_layout_lock;
		xrCriticalSectionGuard layouts(g_input_layout_lock); // a recorder may be resolving one (ApplyVertexLayout)
		xr_vector<SDeclaration*>::iterator iDecl;
		for (iDecl = v_declarations.begin(); iDecl != v_declarations.end(); ++iDecl)
		{
			xr_map<ID3DBlob*, ID3DInputLayout*>::iterator iLayout;
			iLayout = (*iDecl)->vs_to_layout.find(vs->signature->signature);
			if (iLayout != (*iDecl)->vs_to_layout.end())
			{
				//	Release vertex layout
				_RELEASE(iLayout->second);
				(*iDecl)->vs_to_layout.erase(iLayout);
			}
		}
		RCache.invalidate_layout_memo(); // a released layout must not survive as a memo hit
		return;
	}
	Msg("! ERROR: Failed to find compiled vertex-shader '%s'", *vs->cName);
}

//--------------------------------------------------------------------------------------------------------------
SPS* CResourceManager::_CreatePS(LPCSTR _name)
{
	PROF_EVENT("CResourceManager::_CreatePS", PROF_CAT(Streaming));
	// compile under compileGuard only, so creationGuard users (render thread) don't wait for D3DCompile
	xrCriticalSectionGuard compile_guard(compileGuard);
	string_path name;
	xr_strcpy(name, _name);
	if (0 == ::Render->m_MSAASample) xr_strcat(name, "_0");
	if (1 == ::Render->m_MSAASample) xr_strcat(name, "_1");
	if (2 == ::Render->m_MSAASample) xr_strcat(name, "_2");
	if (3 == ::Render->m_MSAASample) xr_strcat(name, "_3");
	if (4 == ::Render->m_MSAASample) xr_strcat(name, "_4");
	if (5 == ::Render->m_MSAASample) xr_strcat(name, "_5");
	if (6 == ::Render->m_MSAASample) xr_strcat(name, "_6");
	if (7 == ::Render->m_MSAASample) xr_strcat(name, "_7");
	LPSTR N = LPSTR(name);
	{
		xrCriticalSectionGuard guard(creationGuard);
		map_PS::iterator I = m_ps.find(N);
		if (I != m_ps.end()) return I->second;
	}
	// registered once compiled; compileGuard keeps another creator of this name out meanwhile
	auto register_ps = [this](SPS* ps)
	{
		xrCriticalSectionGuard guard(creationGuard);
		ps->dwFlags |= xr_resource_flagged::RF_REGISTERED;
		m_ps.insert(mk_pair(*ps->cName, ps));
		return ps;
	};
	{
		SPS* _ps = xr_new<SPS>();
		_ps->set_name(name);
		if (0 == stricmp(_name, "null"))
		{
			_ps->ps = NULL;
			return register_ps(_ps);
		}

		_ps->source = _name;
		_ps->skinning = Engine.External.GetSkinningMode();
		HRESULT const _hr = compile_ps(_name, name, _ps->skinning, _ps);

		VERIFY(SUCCEEDED(_hr));

		CHECK_OR_EXIT(
			!FAILED(_hr),
			make_string("Shader compilation failed, check your log file for additional information.")
		);

		return register_ps(_ps);
	}
}

void CResourceManager::_DeletePS(const SPS* ps)
{
	if (0 == (ps->dwFlags & xr_resource_flagged::RF_REGISTERED)) return;
	xrCriticalSectionGuard guard(creationGuard);
	LPSTR N = LPSTR(*ps->cName);
	map_PS::iterator I = m_ps.find(N);
	if (I != m_ps.end())
	{
		m_ps.erase(I);
		return;
	}
	Msg("! ERROR: Failed to find compiled pixel-shader '%s'", *ps->cName);
}


//--------------------------------------------------------------------------------------------------------------
// Compiles a geometry shader's file for a skinning mode into target, cached as name.
static HRESULT compile_gs(LPCSTR name, int skinning, SGS* target)
{
	string_path cname;
	strconcat(sizeof(cname), cname, ::Render->getShaderPath(), name, ".gs");
	FS.update_path(cname, "$game_shaders$", cname);
	IReader* file = FS.r_open(cname);
	if (!file)
	{
		Msg("DX10: %s is missing. Replace with stub_default.gs", cname);
		strconcat(sizeof(cname), cname, ::Render->getShaderPath(), "stub_default", ".gs");
		FS.update_path(cname, "$game_shaders$", cname);
		file = FS.r_open(cname);
	}
	R_ASSERT2(file, cname);
	HRESULT const _hr = ::Render->shader_compile(name, (DWORD const*)file->pointer(), file->length(), "main", "gs_4_0",
	                                             D3D10_SHADER_PACK_MATRIX_ROW_MAJOR, skinning, (void*&)target);
	FS.r_close(file);
	return _hr;
}

SGS* CResourceManager::_CreateGS(LPCSTR name)
{
	// compile under compileGuard only, so creationGuard users (render thread) don't wait for D3DCompile
	xrCriticalSectionGuard compile_guard(compileGuard);
	LPSTR N = LPSTR(name);
	{
		xrCriticalSectionGuard guard(creationGuard);
		map_GS::iterator I = m_gs.find(N);
		if (I != m_gs.end()) return I->second;
	}
	// registered once compiled; compileGuard keeps another creator of this name out meanwhile
	auto register_gs = [this](SGS* gs)
	{
		xrCriticalSectionGuard guard(creationGuard);
		gs->dwFlags |= xr_resource_flagged::RF_REGISTERED;
		m_gs.insert(mk_pair(*gs->cName, gs));
		return gs;
	};
	{
		SGS* _gs = xr_new<SGS>();
		_gs->set_name(name);
		if (0 == stricmp(name, "null"))
		{
			_gs->gs = NULL;
			return register_gs(_gs);
		}

		_gs->skinning = Engine.External.GetSkinningMode();
		HRESULT const _hr = compile_gs(name, _gs->skinning, _gs);

		VERIFY(SUCCEEDED(_hr));

		CHECK_OR_EXIT(
			!FAILED(_hr),
			make_string("Shader compilation failed, check your log file for additional information.")
		);

		return register_gs(_gs);
	}
}

void CResourceManager::_DeleteGS(const SGS* gs)
{
	if (0 == (gs->dwFlags & xr_resource_flagged::RF_REGISTERED)) return;
	xrCriticalSectionGuard guard(creationGuard);
	LPSTR N = LPSTR(*gs->cName);
	map_GS::iterator I = m_gs.find(N);
	if (I != m_gs.end())
	{
		m_gs.erase(I);
		return;
	}
	Msg("! ERROR: Failed to find compiled geometry shader '%s'", *gs->cName);
}

//--------------------------------------------------------------------------------------------------------------
namespace
{
xrCriticalSection shader_reload_lock;
bool shader_reload_pending = false;
xr_string shader_reload_filter;

// The native shader a record wraps, and the name it was created from: vertex and pixel records keep it apart from
// their variant suffix, the others are named by it.
ID3DVertexShader*& native(SVS& s) { return s.vs; }
ID3DPixelShader*& native(SPS& s) { return s.ps; }
ID3DGeometryShader*& native(SGS& s) { return s.gs; }
#ifdef USE_DX11
ID3D11HullShader*& native(SHS& s) { return s.sh; }
ID3D11DomainShader*& native(SDS& s) { return s.sh; }
ID3D11ComputeShader*& native(SCS& s) { return s.sh; }
#endif
const shared_str& source_of(const SVS& s) { return s.source; }
const shared_str& source_of(const SPS& s) { return s.source; }
template <typename T>
const shared_str& source_of(const T& s) { return s.cName; }

// Compiles a record's current source for the skinning mode it was created under, into fresh.
HRESULT recompile(SVS& s, SVS& fresh) { return compile_vs(*s.source, *s.cName, s.skinning, &fresh); }
HRESULT recompile(SPS& s, SPS& fresh) { return compile_ps(*s.source, *s.cName, s.skinning, &fresh); }
HRESULT recompile(SGS& s, SGS& fresh) { return compile_gs(*s.cName, s.skinning, &fresh); }
#ifdef USE_DX11
template <typename T>
HRESULT recompile(T& s, T& fresh) { return CompileShader(*s.cName, s.skinning, &fresh); }
#endif

// Swaps a fresh compile of every wanted shader of one kind into its record. A shader that fails to compile keeps
// its code; the compiler error is in the log.
template <typename T, typename Map, typename Wanted, typename Retire>
void reload_kind(Map& map, const Wanted& wanted, const Retire& retire, xr_vector<const void*>& swapped, u32& reloaded,
	u32& failed)
{
	for (auto& it : map)
	{
		T* shader = it.second;
		if (!native(*shader) || !wanted(source_of(*shader)))
			continue;
		T fresh{}; // unregistered: its destructor releases what the swap leaves in it
		if (FAILED(recompile(*shader, fresh)))
		{
			++failed;
			continue;
		}
		retire(*shader, fresh);
		std::swap(native(*shader), native(fresh));
		std::swap(shader->constants.table, fresh.constants.table);
		std::swap(shader->constants.m_CBTable, fresh.constants.m_CBTable);
		swapped.push_back(shader);
		++reloaded;
	}
}
} // namespace

void CResourceManager::RequestShaderReload(LPCSTR filter)
{
	xrCriticalSectionGuard guard(shader_reload_lock);
	shader_reload_pending = true;
	shader_reload_filter = filter ? filter : "";
}

// Recompiles from the current source (loose files are read from disk, so edits to them count) and swaps each new
// shader into its record, so every pass using it takes it at once.
void CResourceManager::ServiceShaderReload()
{
	xr_string filter;
	{
		xrCriticalSectionGuard guard(shader_reload_lock);
		if (!shader_reload_pending)
			return;
		shader_reload_pending = false;
		filter = shader_reload_filter;
	}
	xrCriticalSectionGuard guard(creationGuard);
	resetShaderSourceIncludes();
	const auto wanted = [&](const shared_str& source)
	{
		return source.size() && (filter.empty() || strstr(*source, filter.c_str()));
	};
	const auto keep = [](auto&, auto&) {};
	// A vertex shader's input layouts were built against its old signature.
	const auto retire_layouts = [&](SVS& shader, SVS& fresh)
	{
		for (SDeclaration* decl : v_declarations)
		{
			auto layout = decl->vs_to_layout.find(shader.signature->signature);
			if (layout != decl->vs_to_layout.end())
			{
				_RELEASE(layout->second);
				decl->vs_to_layout.erase(layout);
			}
		}
		std::swap(shader.signature, fresh.signature);
	};
	u32 reloaded = 0, failed = 0;
	xr_vector<const void*> swapped;
	reload_kind<SVS>(m_vs, wanted, retire_layouts, swapped, reloaded, failed);
	reload_kind<SPS>(m_ps, wanted, keep, swapped, reloaded, failed);
	reload_kind<SGS>(m_gs, wanted, keep, swapped, reloaded, failed);
#ifdef USE_DX11
	reload_kind<SHS>(m_hs, wanted, keep, swapped, reloaded, failed);
	reload_kind<SDS>(m_ds, wanted, keep, swapped, reloaded, failed);
	reload_kind<SCS>(m_cs, wanted, keep, swapped, reloaded, failed);
#endif

	// A pass's constant table merges its shaders' tables; rebuild it for the new layouts, keeping each constant's
	// setup (blender-specific ones included) and binding the standard setups for names that are new.
	const auto was_swapped = [&](const void* shader)
	{
		return shader && std::find(swapped.begin(), swapped.end(), shader) != swapped.end();
	};
	for (SPass* pass : v_passes)
	{
		const bool changed = was_swapped(pass->ps._get()) || was_swapped(pass->vs._get()) || was_swapped(pass->gs._get())
#ifdef USE_DX11
			|| was_swapped(pass->hs._get()) || was_swapped(pass->ds._get()) || was_swapped(pass->cs._get())
#endif
			;
		if (!changed)
			continue;
		R_constant_table table;
		if (pass->ps)
			table.merge(&pass->ps->constants);
		if (pass->vs)
			table.merge(&pass->vs->constants);
		if (pass->gs)
			table.merge(&pass->gs->constants);
#ifdef USE_DX11
		if (pass->hs)
			table.merge(&pass->hs->constants);
		if (pass->ds)
			table.merge(&pass->ds->constants);
		if (pass->cs)
			table.merge(&pass->cs->constants);
#endif
		CBlender_Compile mapper;
		mapper.MapStandardConstants(table);
		if (pass->constants)
			for (ref_constant& constant : table.table)
				if (R_constant* old = pass->constants->get(*constant->name))
					if (old->handler)
						constant->handler = old->handler;
		pass->constants = _CreateConstantTable(table);
	}
	RCache.Invalidate();
	RCache.invalidate_layout_memo();
	++shader_reload_epoch;
	Msg("* r__shader_reload: %u shaders reloaded, %u kept after errors%s%s", reloaded, failed, filter.empty() ? "" : ", filter ",
		filter.c_str());
}

//--------------------------------------------------------------------------------------------------------------
static BOOL dcl_equal(D3DVERTEXELEMENT9* a, D3DVERTEXELEMENT9* b)
{
	// check sizes
	u32 a_size = D3DXGetDeclLength(a);
	u32 b_size = D3DXGetDeclLength(b);
	if (a_size != b_size) return FALSE;
	return 0 == memcmp(a, b, a_size * sizeof(D3DVERTEXELEMENT9));
}

SDeclaration* CResourceManager::_CreateDecl(D3DVERTEXELEMENT9* dcl)
{
	xrCriticalSectionGuard guard(creationGuard);
	// Search equal code
	for (u32 it = 0; it < v_declarations.size(); it++)
	{
		SDeclaration* D = v_declarations[it];;
		if (dcl_equal(dcl, &*D->dcl_code.begin())) return D;
	}

	// Create _new
	SDeclaration* D = xr_new<SDeclaration>();
	u32 dcl_size = D3DXGetDeclLength(dcl) + 1;
	//	Don't need it for DirectX 10 here
	//CHK_DX					(HW.pDevice->CreateVertexDeclaration(dcl,&D->dcl));
	D->dcl_code.assign(dcl, dcl + dcl_size);
	dx10BufferUtils::ConvertVertexDeclaration(D->dcl_code, D->dx10_dcl_code);
	D->dwFlags |= xr_resource_flagged::RF_REGISTERED;
	v_declarations.push_back(D);
	return D;
}

void CResourceManager::_DeleteDecl(const SDeclaration* dcl)
{
	if (0 == (dcl->dwFlags & xr_resource_flagged::RF_REGISTERED)) return;
	xrCriticalSectionGuard guard(creationGuard);
	if (reclaim(v_declarations, dcl)) return;
	Msg("! ERROR: Failed to find compiled vertex-declarator");
}

//--------------------------------------------------------------------------------------------------------------
R_constant_table* CResourceManager::_CreateConstantTable(R_constant_table& C)
{
	if (C.empty())		return NULL;

	xrCriticalSectionGuard guard(creationGuard);

	for (u32 it = 0; it < v_constant_tables.size(); it++)
		if (v_constant_tables[it]->equal(C))
			return v_constant_tables[it];

	auto NewElem = xr_new<R_constant_table>(C);
	//NewElem->_copy(C);
	NewElem->dwFlags |= xr_resource_flagged::RF_REGISTERED;
	v_constant_tables.push_back(NewElem);
	return NewElem;

	return v_constant_tables.back();
}

void CResourceManager::_DeleteConstantTable(const R_constant_table* C)
{
	if (0 == (C->dwFlags & xr_resource_flagged::RF_REGISTERED)) return;
	xrCriticalSectionGuard guard(creationGuard);
	if (reclaim(v_constant_tables, C)) return;
	Msg("! ERROR: Failed to find compiled constant-table");
}

//--------------------------------------------------------------------------------------------------------------
#ifdef USE_DX11
CRT* CResourceManager::_CreateRT(LPCSTR Name, u32 w, u32 h, D3DFORMAT f, u32 SampleCount, bool useUAV, bool mips)
#else
CRT* CResourceManager::_CreateRT(LPCSTR Name, u32 w, u32 h, D3DFORMAT f, u32 SampleCount, bool mips)
#endif
{
	R_ASSERT(Name && Name[0] && w && h);

	// ***** first pass - search already created RT
	LPSTR N = LPSTR(Name);
	xrCriticalSectionGuard guard(creationGuard);
	map_RT::iterator I = m_rtargets.find(N);
	if (I != m_rtargets.end()) return I->second;
	else
	{
		CRT* RT = xr_new<CRT>();
		RT->dwFlags |= xr_resource_flagged::RF_REGISTERED;
		m_rtargets.insert(mk_pair(RT->set_name(Name), RT));
#ifdef USE_DX11
		if (Device.b_is_Ready) RT->create(Name, w, h, f, SampleCount, useUAV, mips);
#else
		if (Device.b_is_Ready) RT->create(Name, w, h, f, SampleCount, mips);
#endif
		return RT;
	}
}

void CResourceManager::_DeleteRT(const CRT* RT)
{
	if (0 == (RT->dwFlags & xr_resource_flagged::RF_REGISTERED)) return;
	LPSTR N = LPSTR(*RT->cName);
	xrCriticalSectionGuard guard(creationGuard);
	map_RT::iterator I = m_rtargets.find(N);
	if (I != m_rtargets.end())
	{
		m_rtargets.erase(I);
		return;
	}
	Msg("! ERROR: Failed to find render-target '%s'", *RT->cName);
}

//--------------------------------------------------------------------------------------------------------------
void CResourceManager::DBG_VerifyGeoms()
{
	/*
	for (u32 it=0; it<v_geoms.size(); it++)
	{
	SGeometry* G					= v_geoms[it];

	D3DVERTEXELEMENT9		test	[MAX_FVF_DECL_SIZE];
	u32						size	= 0;
	G->dcl->GetDeclaration			(test,(unsigned int*)&size);
	u32 vb_stride					= D3DXGetDeclVertexSize	(test,0);
	u32 vb_stride_cached			= G->vb_stride;
	R_ASSERT						(vb_stride == vb_stride_cached);
	}
	*/
}

SGeometry* CResourceManager::CreateGeom(D3DVERTEXELEMENT9* decl, ID3DVertexBuffer* vb, ID3DIndexBuffer* ib)
{
	xrCriticalSectionGuard guard(creationGuard);
	R_ASSERT(decl && vb);

	SDeclaration* dcl = _CreateDecl(decl);
	u32 vb_stride = D3DXGetDeclVertexSize(decl, 0);

	// ***** first pass - search already loaded shader
	for (u32 it = 0; it < v_geoms.size(); it++)
	{
		SGeometry& G = *(v_geoms[it]);
		if ((G.dcl == dcl) && (G.vb == vb) && (G.ib == ib) && (G.vb_stride == vb_stride)) return v_geoms[it];
	}

	SGeometry* Geom = xr_new<SGeometry>();
	Geom->dwFlags |= xr_resource_flagged::RF_REGISTERED;
	Geom->dcl = dcl;
	Geom->vb = vb;
	Geom->vb_stride = vb_stride;
	Geom->ib = ib;
	v_geoms.push_back(Geom);
	return Geom;
}

SGeometry* CResourceManager::CreateGeom(u32 FVF, ID3DVertexBuffer* vb, ID3DIndexBuffer* ib)
{
	D3DVERTEXELEMENT9 dcl [MAX_FVF_DECL_SIZE];
	xrCriticalSectionGuard guard(creationGuard);
	CHK_DX(D3DXDeclaratorFromFVF(FVF,dcl));
	SGeometry* g = CreateGeom(dcl, vb, ib);
	return g;
}

void CResourceManager::DeleteGeom(const SGeometry* Geom)
{
	if (0 == (Geom->dwFlags & xr_resource_flagged::RF_REGISTERED)) return;
	xrCriticalSectionGuard guard(creationGuard);
	if (reclaim(v_geoms, Geom)) return;
	Msg("! ERROR: Failed to find compiled geometry-declaration");
}

//--------------------------------------------------------------------------------------------------------------
xr_task_group textures_load_tasks;
ref_texture CResourceManager::_CreateTexture(LPCSTR _Name)
{
	PROF_EVENT("_CreateTexture", PROF_CAT(Streaming));
	// DBG_VerifyTextures	();
	if (0 == xr_strcmp(_Name, "null")) return 0;
	//Msg("texture %s", _Name);
	R_ASSERT(_Name && _Name[0]);
	string_path Name;
	xr_strcpy(Name, _Name); //. andy if (strext(Name)) *strext(Name)=0;
	xrCriticalSectionGuard guard(creationGuard);
	fix_texture_name(Name);
	// ***** first pass - search already loaded texture
	LPSTR N = LPSTR(Name);
	map_TextureIt I = m_textures.find(N);
	if (I != m_textures.end()) return I->second;
	else
	{
		CTexture* T = xr_new<CTexture>();
		T->dwFlags |= xr_resource_flagged::RF_REGISTERED;
		m_textures.insert(mk_pair(T->set_name(Name), T));
		T->Preload();
        const ref_texture result(T); // Own caller result before any worker can complete.
        if (Device.b_is_Ready) QueueTextureLoad(result);
        return result;
	}
}

void CResourceManager::QueueTextureLoad(const ref_texture &texture) {
  if (!texture)
    return;
  bool expected = false;
  if (!texture->loadQueued.compare_exchange_strong(expected, true,
                                                   std::memory_order_acq_rel))
    return;
  const DWORD caller = GetCurrentThreadId();
  bool accepted = false;
  try {
    accepted = pendingTextureLoads.Submit(
        texture, texture._get(),
        [](auto work) { textures_load_tasks.run(work); },
        [caller](const ref_texture &owner) {
          if (caller != GetCurrentThreadId()) {
            PROF_THREAD("X-Ray PPL Thread")
          }
          try {
            owner->Load();
          } catch (...) {
            owner->bLoading.store(false, std::memory_order_release);
            owner->loadQueued.store(false, std::memory_order_release);
            throw;
          }
          owner->loadQueued.store(false, std::memory_order_release);
        });
  } catch (...) {
    texture->loadQueued.store(false, std::memory_order_release);
    throw;
  }
  if (!accepted)
    texture->loadQueued.store(false, std::memory_order_release);
}
void CResourceManager::PrefetchTexture(LPCSTR name) {
  const auto texture = _CreateTexture(name);
  xrCriticalSectionGuard guard(creationGuard);
  if (texture && std::find(prefetchedTextures.begin(), prefetchedTextures.end(),
                           texture) == prefetchedTextures.end())
    prefetchedTextures.push_back(texture);
}
void CResourceManager::ReleasePrefetchedTextures() {
  ReleaseTransitionTextures();
  xrCriticalSectionGuard guard(creationGuard);
  prefetchedTextures.clear();
}
void CResourceManager::CollectTextureLoads() {
  xrCriticalSectionGuard guard(creationGuard);
  pendingTextureLoads.Collect();
}
void CResourceManager::DrainTextureLoads(bool close) {
  // Also called by background prefetch: only join initial texture loads here.
  if (close)
    pendingTextureLoads.Close();
  textures_load_tasks.wait();
  CollectTextureLoads();
}

void CResourceManager::_DeleteTexture(const CTexture* T)
{
	// DBG_VerifyTextures	();

	if (0 == (T->dwFlags & xr_resource_flagged::RF_REGISTERED)) return;
	xrCriticalSectionGuard guard(creationGuard);
	LPSTR N = LPSTR(*T->cName);
	map_Texture::iterator I = m_textures.find(N);
	if (I != m_textures.end())
	{
		m_textures.erase(I);
		return;
	}
	Msg("! ERROR: Failed to find texture surface '%s'", *T->cName);
}

CTexture* CResourceManager::_FindTexture(LPCSTR _Name)
{
	if (!_Name || !_Name[0]) return 0;
	if (0 == xr_strcmp(_Name, "null")) return 0;

	string_path Name;
	xr_strcpy(Name, _Name);
	fix_texture_name(Name);

	xrCriticalSectionGuard guard(creationGuard);
	map_TextureIt I = m_textures.find(LPSTR(Name));
	return I != m_textures.end() ? I->second : 0;
}

#ifdef DEBUG
void	CResourceManager::DBG_VerifyTextures	()
{
	map_Texture::iterator I		= m_textures.begin	();
	map_Texture::iterator E		= m_textures.end	();
	for (; I!=E; I++) 
	{
		R_ASSERT(I->first);
		R_ASSERT(I->second);
		R_ASSERT(I->second->cName);
		R_ASSERT(0==xr_strcmp(I->first,*I->second->cName));
	}
}
#endif

//--------------------------------------------------------------------------------------------------------------
CMatrix* CResourceManager::_CreateMatrix(LPCSTR Name)
{
	R_ASSERT(Name && Name[0]);
	if (0 == stricmp(Name, "$null")) return NULL;

	LPSTR N = LPSTR(Name);
	xrCriticalSectionGuard guard(creationGuard);
	map_Matrix::iterator I = m_matrices.find(N);
	if (I != m_matrices.end()) return I->second;
	else
	{
		CMatrix* M = xr_new<CMatrix>();
		M->dwFlags |= xr_resource_flagged::RF_REGISTERED;
		M->dwReference.store(1, std::memory_order_relaxed);
		m_matrices.insert(mk_pair(M->set_name(Name), M));
		return M;
	}
}

void CResourceManager::_DeleteMatrix(const CMatrix* M)
{
	if (0 == (M->dwFlags & xr_resource_flagged::RF_REGISTERED)) return;
	xrCriticalSectionGuard guard(creationGuard);
	LPSTR N = LPSTR(*M->cName);
	map_Matrix::iterator I = m_matrices.find(N);
	if (I != m_matrices.end())
	{
		m_matrices.erase(I);
		return;
	}
	Msg("! ERROR: Failed to find xform-def '%s'", *M->cName);
}

//--------------------------------------------------------------------------------------------------------------
CConstant* CResourceManager::_CreateConstant(LPCSTR Name)
{
	R_ASSERT(Name && Name[0]);
	if (0 == stricmp(Name, "$null")) return NULL;

	LPSTR N = LPSTR(Name);
	xrCriticalSectionGuard guard(creationGuard);
	map_Constant::iterator I = m_constants.find(N);
	if (I != m_constants.end()) return I->second;
	else
	{
		CConstant* C = xr_new<CConstant>();
		C->dwFlags |= xr_resource_flagged::RF_REGISTERED;
		C->dwReference.store(1, std::memory_order_relaxed);
		m_constants.insert(mk_pair(C->set_name(Name), C));
		return C;
	}
}

void CResourceManager::_DeleteConstant(const CConstant* C)
{
	if (0 == (C->dwFlags & xr_resource_flagged::RF_REGISTERED)) return;
	xrCriticalSectionGuard guard(creationGuard);
	LPSTR N = LPSTR(*C->cName);
	map_Constant::iterator I = m_constants.find(N);
	if (I != m_constants.end())
	{
		m_constants.erase(I);
		return;
	}
	Msg("! ERROR: Failed to find R1-constant-def '%s'", *C->cName);
}

//--------------------------------------------------------------------------------------------------------------
bool cmp_tl(const std::pair<u32, ref_texture>& _1, const std::pair<u32, ref_texture>& _2)
{
	return _1.first < _2.first;
}

STextureList* CResourceManager::_CreateTextureList(STextureList& L)
{
	xrCriticalSectionGuard guard(creationGuard);
	std::sort(L.begin(), L.end(), cmp_tl);
	for (u32 it = 0; it < lst_textures.size(); it++)
	{
		STextureList* base = lst_textures[it];
		if (L.equal(*base)) return base;
	}
	STextureList* lst = xr_new<STextureList>(L);
	//lst->_copy(L);
	lst->dwFlags |= xr_resource_flagged::RF_REGISTERED;

	lst_textures.push_back(lst);
	return lst;
}

void CResourceManager::_DeleteTextureList(const STextureList* L)
{
	if (0 == (L->dwFlags & xr_resource_flagged::RF_REGISTERED)) return;
	xrCriticalSectionGuard guard(creationGuard);
	if (reclaim(lst_textures, L)) return;
	Msg("! ERROR: Failed to find compiled list of textures");
}

//--------------------------------------------------------------------------------------------------------------
SMatrixList* CResourceManager::_CreateMatrixList(SMatrixList& L)
{
	BOOL bEmpty = TRUE;
	for (u32 i = 0; i < L.size(); i++)
		if (L[i])
		{
			bEmpty = FALSE;
			break;
		}
	if (bEmpty) return NULL;

	xrCriticalSectionGuard guard(creationGuard);

	for (u32 it = 0; it < lst_matrices.size(); it++)
	{
		SMatrixList* base = lst_matrices[it];
		if (L.equal(*base)) return base;
	}
	SMatrixList* lst = xr_new<SMatrixList>(L);
	//lst->_copy(L);

	lst->dwFlags |= xr_resource_flagged::RF_REGISTERED;
	lst_matrices.push_back(lst);
	return lst;
}

void CResourceManager::_DeleteMatrixList(const SMatrixList* L)
{
	if (0 == (L->dwFlags & xr_resource_flagged::RF_REGISTERED)) return;
	xrCriticalSectionGuard guard(creationGuard);
	if (reclaim(lst_matrices, L)) return;
	Msg("! ERROR: Failed to find compiled list of xform-defs");
}

//--------------------------------------------------------------------------------------------------------------
SConstantList* CResourceManager::_CreateConstantList(SConstantList& L)
{
	BOOL bEmpty = TRUE;
	for (u32 i = 0; i < L.size(); i++)
		if (L[i])
		{
			bEmpty = FALSE;
			break;
		}
	if (bEmpty) return NULL;

	xrCriticalSectionGuard guard(creationGuard);

	for (u32 it = 0; it < lst_constants.size(); it++)
	{
		SConstantList* base = lst_constants[it];
		if (L.equal(*base)) return base;
	}
	SConstantList* lst = xr_new<SConstantList>(L);
	//lst->_copy(L);

	lst->dwFlags |= xr_resource_flagged::RF_REGISTERED;
	lst_constants.push_back(lst);
	return lst;
}

void CResourceManager::_DeleteConstantList(const SConstantList* L)
{
	if (0 == (L->dwFlags & xr_resource_flagged::RF_REGISTERED)) return;
	xrCriticalSectionGuard guard(creationGuard);
	if (reclaim(lst_constants, L)) return;
	Msg("! ERROR: Failed to find compiled list of r1-constant-defs");
}

//--------------------------------------------------------------------------------------------------------------
dx10ConstantBuffer* CResourceManager::_CreateConstantBuffer(ID3DShaderReflectionConstantBuffer* pTable)
{
	VERIFY(pTable);
	xrCriticalSectionGuard guard(creationGuard);
	dx10ConstantBuffer* pTempBuffer = xr_new<dx10ConstantBuffer>(pTable);

	for (u32 it = 0; it < v_constant_buffer.size(); it++)
	{
		dx10ConstantBuffer* buf = v_constant_buffer[it];
		if (pTempBuffer->Similar(*buf))
		{
			xr_delete(pTempBuffer);
			return buf;
		}
	}

	pTempBuffer->dwFlags |= xr_resource_flagged::RF_REGISTERED;
	v_constant_buffer.push_back(pTempBuffer);
	return pTempBuffer;
}

//--------------------------------------------------------------------------------------------------------------
void CResourceManager::_DeleteConstantBuffer(const dx10ConstantBuffer* pBuffer)
{
	if (0 == (pBuffer->dwFlags & xr_resource_flagged::RF_REGISTERED)) return;
	xrCriticalSectionGuard guard(creationGuard);
	if (reclaim(v_constant_buffer, pBuffer)) return;
	Msg("! ERROR: Failed to find compiled constant buffer");
}

void CResourceManager::RecorderSeedConstantBuffers()
{
	xrCriticalSectionGuard guard(creationGuard);
	for (dx10ConstantBuffer* cb : v_constant_buffer)
		cb->RecorderSeed();
}

//--------------------------------------------------------------------------------------------------------------
SInputSignature* CResourceManager::_CreateInputSignature(ID3DBlob* pBlob)
{
	VERIFY(pBlob);
	xrCriticalSectionGuard guard(creationGuard);

	for (u32 it = 0; it < v_input_signature.size(); it++)
	{
		SInputSignature* sign = v_input_signature[it];
		if ((pBlob->GetBufferSize() == sign->signature->GetBufferSize()) &&
			(!(memcmp(pBlob->GetBufferPointer(), sign->signature->GetBufferPointer(), pBlob->GetBufferSize()))))
		{
			return sign;
		}
	}

	SInputSignature* pSign = xr_new<SInputSignature>(pBlob);

	pSign->dwFlags |= xr_resource_flagged::RF_REGISTERED;
	v_input_signature.push_back(pSign);

	return pSign;
}

//--------------------------------------------------------------------------------------------------------------
void CResourceManager::_DeleteInputSignature(const SInputSignature* pSignature)
{
	if (0 == (pSignature->dwFlags & xr_resource_flagged::RF_REGISTERED)) return;
	xrCriticalSectionGuard guard(creationGuard);
	if (reclaim(v_input_signature, pSignature)) return;
	Msg("! ERROR: Failed to find compiled constant buffer");
}

void CResourceManager::RetainTransitionTexture(LPCSTR name)
{
	if (!name || !name[0] || strchr(name, '$'))
		return;
	string_path normalized;
	xr_strcpy(normalized, name);
	fix_texture_name(normalized);
	_strlwr(normalized);
	xrCriticalSectionGuard guard(creationGuard);
	auto i = m_textures.find(normalized);
	if (i == m_textures.end())
		return;
	CTexture* t = i->second;
	if (t->IsLoading() || !t->flags.bLoaded || t->flags.bUser || !t->transitionSourceKey || t->transitionSourceKey != t->ReuseSourceKey())
		return;
	if (std::find(transitionTextures.begin(), transitionTextures.end(), t) == transitionTextures.end())
		transitionTextures.emplace_back(t);
}
void CResourceManager::ValidateTransitionTextures()
{
	xrCriticalSectionGuard guard(creationGuard);
	u64 bytes = 0;
	u32 invalid = 0;
	for (auto i = transitionTextures.begin(); i != transitionTextures.end();)
	{
		if (!(*i)->transitionSourceKey || (*i)->transitionSourceKey != (*i)->ReuseSourceKey())
		{
			i = transitionTextures.erase(i);
			++invalid;
		}
		else
		{
			bytes += (*i)->flags.MemoryUsage;
			++i;
		}
	}
	if (!strstr(Core.Params, "-no_texture_transition_reuse"))
		Msg("[PERF-TEXTURE-REUSE] phase=validate retained=%u invalid=%u bytes=%llu", u32(transitionTextures.size()), invalid, bytes);
}
void CResourceManager::ReleaseTransitionTextures()
{
	xrCriticalSectionGuard guard(creationGuard);
	if (transitionTextures.empty())
		return;
	u32 used = 0;
	u64 bytes = 0;
	for (const auto& t : transitionTextures)
	{
		if (t->dwReference.load(std::memory_order_relaxed) > 1)
		{
			++used;
			bytes += t->flags.MemoryUsage;
		}
	}
	Msg("[PERF-TEXTURE-REUSE] phase=release retained=%u owned_elsewhere=%u bytes=%llu", u32(transitionTextures.size()), used, bytes);
	transitionTextures.clear();
}
