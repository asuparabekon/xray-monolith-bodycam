// Opt-in runtime heap-import tracer. No runtime DLL files are modified.
// Captures ucrtbase/msvcrt/phonon HeapAlloc/HeapReAlloc/HeapFree imports; not all process heaps.
namespace perf_alloc_detail
{
using heap_table = owner_table<12>;
static heap_table heap;
}

namespace perf_heap_hooks
{
using allocate_fn = LPVOID(WINAPI*)(HANDLE, DWORD, SIZE_T);
using reallocate_fn = LPVOID(WINAPI*)(HANDLE, DWORD, LPVOID, SIZE_T);
using free_fn = BOOL(WINAPI*)(HANDLE, DWORD, LPVOID);
static allocate_fn real_allocate = nullptr;
static reallocate_fn real_reallocate = nullptr;
static free_fn real_free = nullptr;
static unsigned installed = 0;
static bool requested = false;
static LPVOID WINAPI allocate(HANDLE heap, DWORD flags, SIZE_T bytes)
{
	void* result = real_allocate(heap, flags, bytes);
	const DWORD error = GetLastError();
	perf_alloc_detail::heap.add(result, bytes);
	SetLastError(error);
	return result;
}
static LPVOID WINAPI reallocate(HANDLE heap, DWORD flags, LPVOID ptr, SIZE_T bytes)
{
	const DWORD before = GetLastError();
	const auto old = perf_alloc_detail::heap.take(ptr);
	SetLastError(before);
	void* result = real_reallocate(heap, flags, ptr, bytes);
	const DWORD error = GetLastError();
	if (result)
		perf_alloc_detail::heap.add(result, bytes);
	else
		perf_alloc_detail::heap.restore(old);
	SetLastError(error);
	return result;
}
static BOOL WINAPI release(HANDLE heap, DWORD flags, LPVOID ptr)
{
	const DWORD before = GetLastError();
	const auto old = perf_alloc_detail::heap.take(ptr);
	SetLastError(before);
	const BOOL result = real_free(heap, flags, ptr);
	const DWORD error = GetLastError();
	if (!result)
		perf_alloc_detail::heap.restore(old);
	SetLastError(error);
	return result;
}
#ifndef PERF_HEAP_TEST // the test drives the hooks directly; no import patching or logging
struct patch
{
	const char* name;
	void** slot;
	void* original;
	void* hook;
};
static patch ucrt_patches[3] = { { "HeapFree", nullptr, nullptr, reinterpret_cast<void*>(&release) },
	{ "HeapReAlloc", nullptr, nullptr, reinterpret_cast<void*>(&reallocate) },
	{ "HeapAlloc", nullptr, nullptr, reinterpret_cast<void*>(&allocate) } };
static patch msvcrt_patches[3] = { { "HeapFree", nullptr, nullptr, reinterpret_cast<void*>(&release) },
	{ "HeapReAlloc", nullptr, nullptr, reinterpret_cast<void*>(&reallocate) },
	{ "HeapAlloc", nullptr, nullptr, reinterpret_cast<void*>(&allocate) } };
static patch phonon_patches[3] = { { "HeapFree", nullptr, nullptr, reinterpret_cast<void*>(&release) },
	{ "HeapReAlloc", nullptr, nullptr, reinterpret_cast<void*>(&reallocate) },
	{ "HeapAlloc", nullptr, nullptr, reinterpret_cast<void*>(&allocate) } };
static bool exchange(patch& p, void* replacement)
{
	DWORD protect = 0;
	if (!VirtualProtect(p.slot, sizeof(void*), PAGE_READWRITE, &protect))
		return false;
	InterlockedExchangePointer(reinterpret_cast<PVOID volatile*>(p.slot), replacement);
	DWORD ignored = 0;
	return !!VirtualProtect(p.slot, sizeof(void*), protect, &ignored);
}
static void install_module(const char* module_name, patch (&patches)[3])
{
	if (patches[0].slot)
		return; // Attempt each loaded runtime once.
	auto* base = reinterpret_cast<unsigned char*>(GetModuleHandleA(module_name));
	if (!base)
		return;
	auto* dos = reinterpret_cast<IMAGE_DOS_HEADER*>(base);
	if (dos->e_magic != IMAGE_DOS_SIGNATURE)
		return;
	auto* nt = reinterpret_cast<IMAGE_NT_HEADERS*>(base + dos->e_lfanew);
	if (nt->Signature != IMAGE_NT_SIGNATURE)
		return;
	const auto& directory = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
	if (!directory.VirtualAddress || !directory.Size || directory.VirtualAddress + directory.Size > nt->OptionalHeader.SizeOfImage)
		return;
	auto* entries = reinterpret_cast<IMAGE_IMPORT_DESCRIPTOR*>(base + directory.VirtualAddress);
	for (size_t i = 0; i < directory.Size / sizeof(*entries) && entries[i].Name; ++i)
	{
		if (!entries[i].OriginalFirstThunk || !entries[i].FirstThunk)
			continue;
		auto* names = reinterpret_cast<IMAGE_THUNK_DATA*>(base + entries[i].OriginalFirstThunk);
		auto* values = reinterpret_cast<IMAGE_THUNK_DATA*>(base + entries[i].FirstThunk);
		for (size_t n = 0; names[n].u1.AddressOfData; ++n)
		{
			if (IMAGE_SNAP_BY_ORDINAL(names[n].u1.Ordinal))
				continue;
			auto* name = reinterpret_cast<IMAGE_IMPORT_BY_NAME*>(base + names[n].u1.AddressOfData);
			for (auto& p : patches)
				if (!strcmp(reinterpret_cast<const char*>(name->Name), p.name))
				{
					if (p.slot)
						return; // Unexpected duplicate import: leave runtime unchanged.
					p.slot = reinterpret_cast<void**>(&values[n].u1.Function);
					p.original = *p.slot;
				}
		}
	}
	for (const auto& p : patches)
		if (!p.slot || !p.original)
			return;
	// Both runtimes must forward to the same unmodified Win32 entry points.
	// Never route a second runtime through another runtime's wrapper.
	if (real_free &&
		(reinterpret_cast<void*>(real_free) != patches[0].original || reinterpret_cast<void*>(real_reallocate) != patches[1].original ||
			reinterpret_cast<void*>(real_allocate) != patches[2].original))
		return;
	real_free = reinterpret_cast<free_fn>(patches[0].original);
	real_reallocate = reinterpret_cast<reallocate_fn>(patches[1].original);
	real_allocate = reinterpret_cast<allocate_fn>(patches[2].original);
	for (auto& p : patches)
	{
		if (!exchange(p, p.hook))
		{
			// Include the current slot because protection restoration may fail after exchange.
			for (auto& undo : patches)
				if (undo.slot && *undo.slot == undo.hook)
					exchange(undo, undo.original);
			return;
		}
	}
	installed += 3;
	// Enable after a complete runtime import set is installed. Earlier allocations are untracked.
	perf_alloc_detail::heap.enabled = true;
}
static void refresh()
{
	if (!requested)
		return;
	install_module("ucrtbase.dll", ucrt_patches);
	install_module("msvcrt.dll", msvcrt_patches);
	install_module("phonon.dll", phonon_patches);
}
static void start()
{
	if (requested)
		return;
	requested = !!strstr(Core.Params, "-perf_native_heap_owners");
	refresh();
}
#endif
}
#ifndef PERF_HEAP_TEST
static void perf_heap_snapshot(const char* phase)
{
	using namespace perf_alloc_detail;
	if (!perf_heap_hooks::requested || heap.inside)
		return;
	perf_heap_hooks::refresh();
	if (!heap.enabled)
	{
		Msg("[NATIVE-HEAP] phase=%s installed=%u active=0", phase, perf_heap_hooks::installed);
		return;
	}
	heap.inside = true;
	static heap_table::row output[heap_table::groups];
	unsigned long long live, objects, missed;
	const size_t count = heap.collect(output, live, objects, missed);
	Msg("[NATIVE-HEAP] phase=%s async=%u installed=%u active=1 live=%llu count=%llu groups=%u dropped=%llu threshold=%u module=%p", phase,
		timeGetTime(), perf_heap_hooks::installed, live, objects, unsigned(count), missed, unsigned(heap_table::minimum),
		GetModuleHandle(nullptr));
	HMODULE modules[256] = {};
	size_t module_count = 0;
	for (size_t i = 0; i < (std::min)(count, size_t(64)); ++i)
	{
		const auto& r = output[i];
		const auto& g = r.value;
		Msg("[NATIVE-HEAP-OWNER] phase=%s id=%u live=%llu count=%llu allocated=%llu freed=%llu stack=%p,%p,%p,%p,%p,%p,%p,%p,%p,%p,%p,%p",
			phase, r.id, g.live, g.count, g.allocated, g.freed, g.stack[0], g.stack[1], g.stack[2], g.stack[3], g.stack[4], g.stack[5],
			g.stack[6], g.stack[7], g.stack[8], g.stack[9], g.stack[10], g.stack[11]);
		for (unsigned j = 0; j < g.depth && j < heap_table::stack_depth; ++j)
		{
			HMODULE module = nullptr;
			if (!GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
					reinterpret_cast<LPCSTR>(g.stack[j]), &module))
				continue;
			bool seen = false;
			for (size_t k = 0; k < module_count; ++k)
				if (modules[k] == module)
				{
					seen = true;
					break;
				}
			if (seen || module_count == 256)
				continue;
			modules[module_count++] = module;
			char path[MAX_PATH] = {};
			GetModuleFileNameA(module, path, MAX_PATH);
			auto* b = reinterpret_cast<unsigned char*>(module);
			auto* d = reinterpret_cast<IMAGE_DOS_HEADER*>(b);
			const auto* nt = reinterpret_cast<IMAGE_NT_HEADERS*>(b + d->e_lfanew);
			Msg("[NATIVE-HEAP-MODULE] phase=%s base=%p bytes=%u path=%s", phase, module, nt->OptionalHeader.SizeOfImage, path);
		}
	}
	heap.inside = false;
}
#endif
