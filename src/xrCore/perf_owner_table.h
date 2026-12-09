#pragma once
// Live-allocation table shared by the engine allocator (perf_alloc.inl) and runtime heap (perf_heap.inl) tracers.
// Needs SRWLOCK, CaptureStackBackTrace, memcpy/memcmp and std::sort before inclusion.
#include <atomic>
namespace perf_alloc_detail
{
// Live blocks of at least `minimum` bytes, grouped by allocating call stack.
// Plain data so a static instance is zero-initialized before any allocation:
// a zeroed SRWLOCK is SRWLOCK_INIT.
template <size_t StackDepth>
struct owner_table
{
	static constexpr size_t slots = 65536;
	static constexpr size_t groups = 8192;
	static constexpr size_t stack_depth = StackDepth;
	static constexpr size_t minimum = 65536;
	struct block
	{
		void* ptr;
		size_t bytes;
		unsigned owner;
	};
	struct group
	{
		void* stack[StackDepth];
		unsigned depth;
		unsigned long long live, allocated, freed, count;
	};
	struct row
	{
		unsigned id;
		group value;
	};
	block blocks[slots];
	group owners[groups];
	SRWLOCK lock;
	std::atomic<bool> enabled;
	unsigned long long dropped;
	size_t occupancy;
	// Set while this table records or reports, so its own allocations are not tracked.
	static thread_local bool inside;

	static size_t home(void* p) { return ((reinterpret_cast<size_t>(p) >> 4) * 11400714819323198485ull) & (slots - 1); }
	static size_t next(size_t i) { return (i + 1) & (slots - 1); }

	// Linear probing with backward-shift deletion, so no tombstones are needed.
	block take(void* p)
	{
		block out = {};
		if (!enabled || !p)
			return out;
		AcquireSRWLockExclusive(&lock);
		for (size_t n = 0, i = home(p); n < slots && blocks[i].ptr; ++n, i = next(i))
		{
			if (blocks[i].ptr != p)
				continue;
			out = blocks[i];
			auto& g = owners[out.owner];
			g.live -= out.bytes;
			g.freed += out.bytes;
			--g.count;
			--occupancy;
			size_t hole = i;
			for (size_t j = next(i); blocks[j].ptr; j = next(j))
			{
				const size_t h = home(blocks[j].ptr);
				if (((j - h) & (slots - 1)) >= ((j - hole) & (slots - 1)))
				{
					blocks[hole] = blocks[j];
					hole = j;
				}
			}
			blocks[hole] = {};
			break;
		}
		ReleaseSRWLockExclusive(&lock);
		return out;
	}
	// Caller holds the lock. False when the table is full.
	bool insert(const block& b)
	{
		if (occupancy >= slots - 1)
			return false;
		size_t i = home(b.ptr);
		while (blocks[i].ptr)
			i = next(i);
		blocks[i] = b;
		++occupancy;
		auto& g = owners[b.owner];
		g.live += b.bytes;
		++g.count;
		return true;
	}
	void add(void* p, size_t bytes)
	{
		if (!enabled || inside || !p || bytes < minimum)
			return;
		inside = true;
		void* frames[StackDepth] = {};
		const unsigned count = CaptureStackBackTrace(2, StackDepth, frames, nullptr);
		// depth 0 marks a free group, so an empty stack is stored as depth 1 (all frames null).
		const unsigned depth = count ? count : 1;
		size_t hash = 0;
		for (unsigned i = 0; i < count; ++i)
			hash = (hash * 16777619) ^ reinterpret_cast<size_t>(frames[i]);
		AcquireSRWLockExclusive(&lock);
		size_t gidx = hash & (groups - 1);
		bool found = false;
		for (size_t n = 0; n < groups; ++n, gidx = (gidx + 1) & (groups - 1))
		{
			auto& g = owners[gidx];
			if (!g.depth)
			{
				memcpy(g.stack, frames, sizeof(frames));
				g.depth = depth;
				found = true;
				break;
			}
			if (g.depth == depth && !memcmp(g.stack, frames, sizeof(frames)))
			{
				found = true;
				break;
			}
		}
		if (found && insert({ p, bytes, unsigned(gidx) }))
			owners[gidx].allocated += bytes;
		else
			++dropped;
		ReleaseSRWLockExclusive(&lock);
		inside = false;
	}
	// Re-inserts a block taken before a reallocation or free that failed.
	void restore(const block& b)
	{
		if (!b.ptr)
			return;
		AcquireSRWLockExclusive(&lock);
		if (insert(b))
			owners[b.owner].freed -= b.bytes;
		else
			++dropped;
		ReleaseSRWLockExclusive(&lock);
	}
	// Copies live groups into out (sorted by live bytes, largest first); returns the group count.
	size_t collect(row* out, unsigned long long& live, unsigned long long& objects, unsigned long long& missed)
	{
		size_t count = 0;
		live = objects = 0;
		AcquireSRWLockExclusive(&lock);
		for (unsigned i = 0; i < groups; ++i)
			if (owners[i].live)
			{
				out[count++] = { i, owners[i] };
				live += owners[i].live;
				objects += owners[i].count;
			}
		missed = dropped;
		ReleaseSRWLockExclusive(&lock);
		std::sort(out, out + count, [](const row& a, const row& b) { return a.value.live > b.value.live; });
		return count;
	}
};
template <size_t StackDepth>
thread_local bool owner_table<StackDepth>::inside = false;
}
