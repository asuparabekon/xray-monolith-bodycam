// Included once, by r4_loader.cpp.

#include "../../3rd party/meshoptimizer/meshoptimizer.h"

// MT_TREE_ST index reorder, load-time scratch shared by the visual pre-scan and LoadBuffers
namespace
{
struct tree_ib_range
{
	u32 vb_id, v_base, v_count;
	u32 ib_id, i_base, i_count;
	u32 pos_offset;
};

struct tree_vb_span
{
	u32 vb_id, v_base, v_end, pos_offset;
};

xr_vector<tree_ib_range> tree_ranges;
xr_vector<Fvector> tree_positions;
xr_vector<u32> tree_idx_a, tree_idx_b;
u32 tree_stat_cache = 0;
u32 tree_stat_overdraw = 0;
u32 tree_stat_skipped = 0;
u32 tree_stat_dup = 0;
u64 tree_stat_ticks = 0;
u32 tree_acmr_reported = 0;

bool tree_range_by_ib(const tree_ib_range& a, const tree_ib_range& b)
{
	if (a.ib_id != b.ib_id)
		return a.ib_id < b.ib_id;
	return a.i_base < b.i_base;
}

bool tree_range_by_vb(const u32 a, const u32 b)
{
	const tree_ib_range& ra = tree_ranges[a];
	const tree_ib_range& rb = tree_ranges[b];
	if (ra.vb_id != rb.vb_id)
		return ra.vb_id < rb.vb_id;
	return ra.v_base < rb.v_base;
}

void tree_ib_clear()
{
	// the merged position scratch runs to megabytes so hand the capacity back
	tree_ranges.clear_and_free();
	tree_positions.clear_and_free();
	tree_idx_a.clear_and_free();
	tree_idx_b.clear_and_free();
	tree_stat_cache = 0;
	tree_stat_overdraw = 0;
	tree_stat_skipped = 0;
	tree_stat_dup = 0;
	tree_stat_ticks = 0;
	tree_acmr_reported = 0;
}

// the reorder only reads the first 12 bytes of a vertex so anything else is left alone
bool tree_decl_pos_is_float3(const D3DVERTEXELEMENT9* dcl)
{
	for (u32 i = 0; i <= MAXD3DDECLLENGTH; ++i)
	{
		if (0xFF == dcl[i].Stream)
			break;
		if (D3DDECLUSAGE_POSITION == dcl[i].Usage && 0 == dcl[i].UsageIndex)
			return (D3DDECLTYPE_FLOAT3 == dcl[i].Type) && (0 == dcl[i].Offset);
	}
	return false;
}

// 32 entry fifo post transform cache model, matches the W0-5 offline measurement
float tree_ib_acmr(const u32* idx, u32 count)
{
	u32 fifo[32];
	u32 head = 0;
	u32 fill = 0;
	u32 misses = 0;
	for (u32 k = 0; k < count; ++k)
	{
		const u32 v = idx[k];
		bool hit = false;
		for (u32 j = 0; j < fill; ++j)
			if (fifo[j] == v)
			{
				hit = true;
				break;
			}
		if (hit)
			continue;
		++misses;
		if (fill < 32)
			fifo[fill++] = v;
		else
		{
			fifo[head] = v;
			head = (head + 1) & 31;
		}
	}
	return count ? (float(misses) * 3.f / float(count)) : 0.f;
}

// collect every MT_TREE_ST vb/ib window, indices are local to the range
void tree_ib_prescan(IReader* fs)
{
	tree_ib_clear();

	CTimer t;
	t.Start();

	IReader* vis = fs->open_chunk(fsL_VISUALS);
	if (0 == vis)
		return;

	IReader* chunk = 0;
	u32 index = 0;
	while ((chunk = vis->open_chunk(index)) != 0)
	{
		ogf_header H = {};
		chunk->r_chunk_safe(OGF_HEADER, &H, sizeof(H));
		if (MT_TREE_ST == H.type && chunk->find_chunk(OGF_GCONTAINER))
		{
			tree_ib_range r;
			r.vb_id = chunk->r_u32();
			r.v_base = chunk->r_u32();
			r.v_count = chunk->r_u32();
			r.ib_id = chunk->r_u32();
			r.i_base = chunk->r_u32();
			r.i_count = chunk->r_u32();
			r.pos_offset = u32(-1);
			tree_ranges.push_back(r);
		}
		chunk->close();
		++index;
	}
	vis->close();

	std::sort(tree_ranges.begin(), tree_ranges.end(), tree_range_by_ib);
	tree_stat_ticks += t.GetElapsed_ticks();
}

// second fsL_VB pass, pulls only the position floats of the windows the tree ranges address
void tree_ib_read_positions(CStreamReader* base_fs)
{
	if (tree_ranges.empty())
		return;

	xr_vector<u32> order(tree_ranges.size());
	for (u32 i = 0; i < order.size(); ++i)
		order[i] = i;
	std::sort(order.begin(), order.end(), tree_range_by_vb);

	// merge the overlapping windows so each vertex is read at most once
	xr_vector<tree_vb_span> spans;
	xr_vector<u32> range_span(tree_ranges.size(), u32(-1));
	for (u32 k = 0; k < order.size(); ++k)
	{
		const u32 ri = order[k];
		const tree_ib_range& r = tree_ranges[ri];
		if (0 == r.v_count)
			continue;
		if (!spans.empty() && spans.back().vb_id == r.vb_id && r.v_base <= spans.back().v_end)
		{
			if (r.v_base + r.v_count > spans.back().v_end)
				spans.back().v_end = r.v_base + r.v_count;
		}
		else
		{
			tree_vb_span s = { r.vb_id, r.v_base, r.v_base + r.v_count, 0 };
			spans.push_back(s);
		}
		range_span[ri] = u32(spans.size() - 1);
	}

	u32 total = 0;
	for (u32 s = 0; s < spans.size(); ++s)
	{
		spans[s].pos_offset = total;
		total += spans[s].v_end - spans[s].v_base;
	}
	if (0 == total)
		return;
	tree_positions.resize(total);

	xr_vector<u8> span_ok(spans.size(), 0);
	xr_vector<u8> raw;

	CStreamReader* fs = base_fs->open_chunk(fsL_VB);
	if (fs)
	{
		const u32 count = fs->r_u32();
		const u32 bufferSize = (MAXD3DDECLLENGTH + 1) * sizeof(D3DVERTEXELEMENT9);
		D3DVERTEXELEMENT9* dcl = (D3DVERTEXELEMENT9*)_alloca(bufferSize);
		u32 s = 0;
		for (u32 i = 0; i < count; ++i)
		{
			fs->r(dcl, bufferSize);
			fs->advance(-(int)bufferSize);
			const u32 dcl_len = D3DXGetDeclLength(dcl) + 1;
			fs->advance(int(dcl_len * sizeof(D3DVERTEXELEMENT9)));

			const u32 v_count = fs->r_u32();
			const u32 v_size = D3DXGetDeclVertexSize(dcl, 0);
			const bool pos_ok = tree_decl_pos_is_float3(dcl) && v_size >= sizeof(Fvector);

			while (s < spans.size() && spans[s].vb_id < i)
				++s;

			if (!pos_ok && s < spans.size() && spans[s].vb_id == i)
				Msg("! [TREE-IB] vb %d position is not float3 at offset 0, its tree ranges are skipped", i);

			u32 cursor = 0;
			while (s < spans.size() && spans[s].vb_id == i)
			{
				const tree_vb_span& sp = spans[s];
				if (pos_ok && sp.v_end <= v_count && sp.v_base >= cursor)
				{
					const u32 n = sp.v_end - sp.v_base;
					fs->advance(int((sp.v_base - cursor) * v_size));
					raw.resize(n * v_size);
					fs->r(&raw[0], n * v_size);
					Fvector* dst = &tree_positions[sp.pos_offset];
					for (u32 v = 0; v < n; ++v)
						CopyMemory(&dst[v], &raw[v * v_size], sizeof(Fvector));
					cursor = sp.v_end;
					span_ok[s] = 1;
				}
				++s;
			}
			fs->advance(int((v_count - cursor) * v_size));
		}
		fs->close();
	}

	for (u32 ri = 0; ri < tree_ranges.size(); ++ri)
	{
		const u32 s = range_span[ri];
		if (u32(-1) == s || 0 == span_ok[s])
			continue;
		tree_ranges[ri].pos_offset = spans[s].pos_offset + (tree_ranges[ri].v_base - spans[s].v_base);
	}
}

// cache pass then overdraw over the cache pass output, in place on the ram index payload
void tree_ib_reorder(u32 ib_id, u16* data, u32 ib_count, u32& cursor)
{
	const bool acmr_dbg = ps_r__svp_stats >= 2;

	while (cursor < tree_ranges.size() && tree_ranges[cursor].ib_id < ib_id)
	{
		++tree_stat_skipped;
		++cursor;
	}

	// instances share geometry so the sorted list repeats the same window, only unique ones are worked
	u32 prev_base = 0;
	u32 prev_count = 0;
	bool have_prev = false;

	while (cursor < tree_ranges.size() && tree_ranges[cursor].ib_id == ib_id)
	{
		const tree_ib_range& r = tree_ranges[cursor++];
		if (have_prev && r.i_base == prev_base && r.i_count == prev_count)
		{
			++tree_stat_dup;
			continue;
		}
		// a partial overlap would rewrite indices the previous window already reordered
		if (have_prev && r.i_base < prev_base + prev_count)
		{
			Msg("! [TREE-IB] range overlap, skipped");
			++tree_stat_skipped;
			continue;
		}
		prev_base = r.i_base;
		prev_count = r.i_count;
		have_prev = true;

		if (u32(-1) == r.pos_offset || 0 == r.i_count || (r.i_count % 3) || 0 == r.v_count || r.i_base + r.i_count > ib_count)
		{
			++tree_stat_skipped;
			continue;
		}

		tree_idx_a.resize(r.i_count);
		tree_idx_b.resize(r.i_count);
		u32 max_idx = 0;
		for (u32 k = 0; k < r.i_count; ++k)
		{
			const u32 v = data[r.i_base + k];
			tree_idx_a[k] = v;
			if (v > max_idx)
				max_idx = v;
		}
		if (max_idx >= r.v_count)
		{
			++tree_stat_skipped;
			continue;
		}

		// the model only runs for the windows that get reported, it is o(n) per index
		const bool acmr_sample = acmr_dbg && tree_acmr_reported < 3;
		const float acmr_before = acmr_sample ? tree_ib_acmr(&tree_idx_a[0], r.i_count) : 0.f;

		meshopt_optimizeVertexCache(&tree_idx_b[0], &tree_idx_a[0], r.i_count, r.v_count);
		++tree_stat_cache;
		meshopt_optimizeOverdraw(
			&tree_idx_a[0], &tree_idx_b[0], r.i_count, &tree_positions[r.pos_offset].x, r.v_count, sizeof(Fvector), 1.05f);
		++tree_stat_overdraw;

		for (u32 k = 0; k < r.i_count; ++k)
			data[r.i_base + k] = u16(tree_idx_a[k]);

		// the dedupe above already advanced past the repeats so every sample is a distinct window
		if (acmr_sample)
		{
			Msg("* [TREE-IB] acmr32 sample %d tris %d before %.3f after %.3f", tree_acmr_reported, r.i_count / 3, acmr_before,
				tree_ib_acmr(&tree_idx_a[0], r.i_count));
			++tree_acmr_reported;
		}
	}
}
}
