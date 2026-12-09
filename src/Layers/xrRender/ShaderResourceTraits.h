#pragma once

#ifdef USE_DX11

#	include "ResourceManager.h"

template <typename T>
struct ShaderTypeTraits;

template <>
struct ShaderTypeTraits<SHS>
{
	typedef CResourceManager::map_HS MapType;
	typedef ID3D11HullShader DXIface;

	static inline const char* GetShaderExt() { return ".hs"; }
	static inline const char* GetCompilationTarget() { return "hs_5_0"; }

	static inline DXIface* CreateHWShader(DWORD const* buffer, size_t size)
	{
		DXIface* hs = 0;
		R_CHK(HW.pDevice->CreateHullShader(buffer, size, NULL, &hs));
		return hs;
	}

	static inline u32 GetShaderDest() { return RC_dest_hull; }
};

template <>
struct ShaderTypeTraits<SDS>
{
	typedef CResourceManager::map_DS MapType;
	typedef ID3D11DomainShader DXIface;

	static inline const char* GetShaderExt() { return ".ds"; }
	static inline const char* GetCompilationTarget() { return "ds_5_0"; }

	static inline DXIface* CreateHWShader(DWORD const* buffer, size_t size)
	{
		DXIface* hs = 0;
		R_CHK(HW.pDevice->CreateDomainShader(buffer, size, NULL, &hs));
		return hs;
	}

	static inline u32 GetShaderDest() { return RC_dest_domain; }
};

template <>
struct ShaderTypeTraits<SCS>
{
	typedef CResourceManager::map_CS MapType;
	typedef ID3D11ComputeShader DXIface;

	static inline const char* GetShaderExt() { return ".cs"; }
	static inline const char* GetCompilationTarget() { return "cs_5_0"; }

	static inline DXIface* CreateHWShader(DWORD const* buffer, size_t size)
	{
		DXIface* cs = 0;
		// the feature level 11_0 device refuses a shader with a UAV past u7
		ID3DShaderReflection* reflection = 0;
		const bool past = SUCCEEDED(D3DReflect(buffer, size, IID_PPV_ARGS(&reflection))) &&
			(reflection->GetRequiresFlags() & D3D_SHADER_REQUIRES_64_UAVS);
		_RELEASE(reflection);
		if (past)
		{
			Msg("! compute shader binds a UAV past u7 and is not created");
			return cs;
		}
		R_CHK(HW.pDevice->CreateComputeShader(buffer, size, NULL, &cs));
		return cs;
	}

	static inline u32 GetShaderDest() { return RC_dest_compute; }
};

template <>
inline CResourceManager::map_DS& CResourceManager::GetShaderMap() { return m_ds; }

template <>
inline CResourceManager::map_HS& CResourceManager::GetShaderMap() { return m_hs; }

template <>
inline CResourceManager::map_CS& CResourceManager::GetShaderMap() { return m_cs; }

// Compiles a hull, domain or compute shader's file (name, with any "(defines)") for a skinning mode into target.
template <typename T>
inline HRESULT CompileShader(const char* name, int skinning, T* target)
{
	string_path shName;
	const char* pchr = strchr(name, '(');
	ptrdiff_t strSize = pchr ? pchr - name : xr_strlen(name);
	strncpy(shName, name, strSize);
	shName[strSize] = 0;

	string_path cname;
	strconcat(sizeof(cname), cname, ::Render->getShaderPath(), shName, ShaderTypeTraits<T>::GetShaderExt());
	FS.update_path(cname, "$game_shaders$", cname);
	IReader* file = FS.r_open(cname);
	R_ASSERT2(file, cname);
	HRESULT const _hr = ::Render->shader_compile(name, (DWORD const*)file->pointer(), file->length(), "main",
	                                             ShaderTypeTraits<T>::GetCompilationTarget(), D3D10_SHADER_PACK_MATRIX_ROW_MAJOR,
	                                             skinning, (void*&)target);
	FS.r_close(file);
	return _hr;
}

template <typename T>
inline T* CResourceManager::CreateShader(const char* name)
{
	// compile under compileGuard only, so creationGuard users (render thread) don't wait for D3DCompile
	xrCriticalSectionGuard compile_guard(compileGuard);
	ShaderTypeTraits<T>::MapType& sh_map = GetShaderMap<ShaderTypeTraits<T>::MapType>();
	LPSTR N = LPSTR(name);
	{
		xrCriticalSectionGuard guard(creationGuard);
		ShaderTypeTraits<T>::MapType::iterator I = sh_map.find(N);
		if (I != sh_map.end())
			return I->second;
	}
	// registered once compiled; compileGuard keeps another creator of this name out meanwhile
	auto register_sh = [this, &sh_map](T* sh)
	{
		xrCriticalSectionGuard guard(creationGuard);
		sh->dwFlags |= xr_resource_flagged::RF_REGISTERED;
		sh_map.insert(mk_pair(*sh->cName, sh));
		return sh;
	};
	{
		T* sh = xr_new<T>();

		sh->set_name(name);
		if (0 == stricmp(name, "null"))
		{
			sh->sh = NULL;
			return register_sh(sh);
		}

		sh->skinning = Engine.External.GetSkinningMode();
		HRESULT const _hr = CompileShader(name, sh->skinning, sh);

		VERIFY(SUCCEEDED(_hr));

		CHECK_OR_EXIT(
			!FAILED(_hr),
			make_string("Shader compilation failed, check your log file for additional information.")
		);

		return register_sh(sh);
	}
}

template <typename T>
inline void CResourceManager::DestroyShader(const T* sh)
{
	xrCriticalSectionGuard guard(creationGuard);
	ShaderTypeTraits<T>::MapType& sh_map = GetShaderMap<ShaderTypeTraits<T>::MapType>();

	if (0 == (sh->dwFlags & xr_resource_flagged::RF_REGISTERED))
		return;

	LPSTR N = LPSTR(*sh->cName);
	typename ShaderTypeTraits<T>::MapType::iterator I = sh_map.find(N);

	if (I != sh_map.end())
	{
		sh_map.erase(I);
		return;
	}
	Msg("! ERROR: Failed to find compiled geometry shader '%s'", *sh->cName);
}

#endif
