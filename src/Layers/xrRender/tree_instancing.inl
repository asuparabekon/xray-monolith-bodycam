// Included once, by r__dsgraph_render.cpp: these run per packet.

// Static tree (MU) instances of one mesh in one pass draw as a single instanced call through "<vs>_inst", a twin
// of the pass VS that reads xform and lighting per instance from the instance ring (nine rows, FTreeVisual::InstanceRows).
// Without a fitting twin the pass keeps today's draw per instance.
namespace
{
struct TreeTwin
{
	ref_vs src_vs; // held so no other pass can reuse the key pointers while the entry lives
	ref_ctable src_cs;
	ref_vs vs;
	ref_ctable cs;
	u32 rows = 0;
	bool ok = false;
};

constexpr u32 TREE_ROWS = 9;
constexpr u32 TREE_RING = 8192; // instances
xr_map<std::pair<const void*, const void*>, TreeTwin> s_tree_twins;
// one instance ring per render context: a recording appends to its own buffer, never to one the immediate context
// may still be drawing from
struct TreeRing
{
	ID3D11Buffer* buf = nullptr;
	ID3D11ShaderResourceView* srv = nullptr;
	u32 cursor = 0;
	s32 bound = -1;
	const R_dsgraph::RenderPacket* first = nullptr;
	const TreeTwin* twin = nullptr;
	xr_vector<FTreeVisual_ST*> items;
};
TreeRing s_tree_rings[render_context::COUNT];
bool s_tree_tried = false;
xrCriticalSection s_tree_lock; // the twins map and buffer creation: a recorder thread draws trees while the main thread does
TreeRing& ring() { return s_tree_rings[g_render_ctx->index]; }

bool tree_buffer()
{
	if (s_tree_tried)
		return s_tree_rings[0].srv != nullptr;
	s_tree_tried = true;
	// runs append to the ring with NO_OVERWRITE, which a dynamic SRV buffer allows only with this option
	D3D11_FEATURE_DATA_D3D11_OPTIONS options = {};
	if (FAILED(HW.pDevice->CheckFeatureSupport(D3D11_FEATURE_D3D11_OPTIONS, &options, sizeof(options))) ||
		!options.MapNoOverwriteOnDynamicBufferSRV)
	{
		Msg("[TREE-INST] no NO_OVERWRITE map on dynamic SRV buffers, trees draw per instance");
		return false;
	}
	D3D11_BUFFER_DESC desc = {};
	desc.ByteWidth = TREE_RING * TREE_ROWS * sizeof(Fvector4);
	desc.Usage = D3D11_USAGE_DYNAMIC;
	desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
	desc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
	D3D11_SHADER_RESOURCE_VIEW_DESC view = {};
	view.Format = DXGI_FORMAT_R32G32B32A32_UINT;
	view.ViewDimension = D3D11_SRV_DIMENSION_BUFFER;
	view.Buffer.NumElements = TREE_RING * TREE_ROWS;
	for (TreeRing& r : s_tree_rings)
	{
		if (FAILED(HW.pDevice->CreateBuffer(&desc, nullptr, &r.buf)) ||
			FAILED(HW.pDevice->CreateShaderResourceView(r.buf, &view, &r.srv)))
		{
			for (TreeRing& f : s_tree_rings)
			{
				_RELEASE(f.srv);
				_RELEASE(f.buf);
			}
			Msg("[TREE-INST] instance buffer create failed, trees draw per instance");
			return false;
		}
		r.cursor = TREE_RING; // the first map discards
	}
	return true;
}

const SPass* tree_pass(const R_dsgraph::RenderPacket& p)
{
	for (const ref_selement& E : p.item.pVisual->shader->E)
		if (E)
			for (const ref_pass& P : E->passes)
				if (P && P->vs._get() == p.pVS && P->constants._get() == p.pCS)
					return P._get();
	return nullptr;
}

TreeTwin tree_make(const SPass& P)
{
	TreeTwin t;
	t.src_vs = P.vs;
	t.src_cs = P.constants;
	string_path name, file;
	strconcat(sizeof(name), name, P.vs->cName.c_str(), "_inst");
	strconcat(sizeof(file), file, ::Render->getShaderPath(), name, ".vs");
	LPCSTR status = nullptr;
	if (!FS.exist("$game_shaders$", file))
		status = "missing";
	else
	{
		t.vs = DEV->_CreateVS(name);
		R_constant_table table;
		table.merge(&P.ps->constants);
		table.merge(&t.vs->constants);
		if (P.gs)
			table.merge(&P.gs->constants);
		if (P.hs)
			table.merge(&P.hs->constants);
		if (P.ds)
			table.merge(&P.ds->constants);
		R_constant* rows = table.get("tree_rows");
		R_constant* draw = table.get("tree_draw");
		const u32 slot = rows ? u32(rows->samp.index) - CTexture::rstVertex : 0;
		if (!rows || rows->destination != RC_dest_sampler || rows->type != RC_dx10texture ||
			slot < CBackend::mtMaxVertexShaderTextures || slot >= 128 || !draw || !(draw->destination & RC_dest_vertex))
			status = "has no tree_rows/tree_draw";
		for (LPCSTR per_instance : { "m_xform", "m_xform_v", "c_scale", "c_bias", "c_sun", "triLOD" })
			if (!status && table.get(per_instance))
				status = "still reads a per-instance constant";
		// the pass texture list binds by the original VS slots, so the twin must keep them; a parsed shader
		// table is sorted by name text while get() searches by name pointer, so it is scanned instead
		for (const ref_constant& C : t.vs->constants.table)
		{
			if (status || C->destination != RC_dest_sampler || C->name == rows->name)
				continue;
			const auto& src = P.vs->constants.table;
			const auto O = std::find_if(src.begin(), src.end(), [&](const ref_constant& S) { return S->name == C->name; });
			if (O == src.end() || (*O)->samp.index != C->samp.index)
				status = "moves a VS texture slot";
		}
		if (!status)
		{
			for (ref_constant& C : table.table)
			{
				R_constant* src = P.constants ? P.constants->get(C->name) : nullptr;
				if (src)
					C->handler = src->handler;
			}
			t.cs = DEV->_CreateConstantTable(table);
			t.rows = slot;
			t.ok = true;
		}
	}
	if (status)
		Msg("[TREE-INST] %s %s, its trees draw per instance", name, status);
	return t;
}

const TreeTwin* tree_twin_for(const R_dsgraph::RenderPacket& p)
{
	if (!ps_r__tree_inst || p.item.pMatrix || p.item.pVisual->Type != MT_TREE_ST)
		return nullptr;
	xrCriticalSectionGuard guard(s_tree_lock);
	if (!tree_buffer())
		return nullptr;
	const auto key = std::make_pair((const void*)p.pVS, (const void*)p.pCS);
	auto it = s_tree_twins.find(key);
	if (it == s_tree_twins.end())
	{
		const SPass* P = tree_pass(p);
		it = s_tree_twins.emplace(key, P ? tree_make(*P) : TreeTwin()).first;
	}
	return it->second.ok ? &it->second : nullptr;
}

bool tree_same(const R_dsgraph::RenderPacket& a, const R_dsgraph::RenderPacket& b)
{
	if (a.pState != b.pState || a.pGS != b.pGS || a.pHS != b.pHS || a.pDS != b.pDS || a.pVS != b.pVS || a.pPS != b.pPS ||
		a.pCS != b.pCS || a.pTextures != b.pTextures || a.meshKey != b.meshKey || b.item.pMatrix ||
		b.item.pVisual->Type != MT_TREE_ST)
		return false;
	const FTreeVisual_ST* A = static_cast<FTreeVisual_ST*>(a.item.pVisual);
	const FTreeVisual_ST* B = static_cast<FTreeVisual_ST*>(b.item.pVisual);
	return A->rm_geom._get() == B->rm_geom._get() && A->vBase == B->vBase && A->vCount == B->vCount &&
		A->iBase == B->iBase && A->dwPrimitives == B->dwPrimitives;
}

void tree_flush()
{
	const u32 n = u32(ring().items.size());
	if (!n)
		return;
	if (ring().cursor + n > TREE_RING)
		ring().cursor = 0;
	D3D11_MAPPED_SUBRESOURCE sub;
	if (FAILED(RContext()->Map(ring().buf, 0, ring().cursor ? D3D11_MAP_WRITE_NO_OVERWRITE : D3D11_MAP_WRITE_DISCARD, 0, &sub)))
	{
		Msg("! [TREE-INST] instance buffer map failed, %u tree instances skipped", n);
		ring().items.clear();
		return;
	}
	Fvector4* rows = (Fvector4*)sub.pData + ring().cursor * TREE_ROWS;
	for (FTreeVisual_ST* T : ring().items)
	{
		T->InstanceRows(rows);
		rows += TREE_ROWS;
	}
	RContext()->Unmap(ring().buf, 0);
	if (ring().bound != s32(ring().twin->rows))
	{
		RContext()->VSSetShaderResources(ring().twin->rows, 1, &ring().srv);
		ring().bound = s32(ring().twin->rows);
	}
	static shared_str strDraw("tree_draw");
	RCache.set_c(strDraw, float(ring().cursor), 0.f, 0.f, 0.f);
	ring().items.front()->RenderInstances(n);
	ring().cursor += n;
	ring().items.clear();
}
}

void CDSGraphManager::tree_inst_release()
{
	s_tree_twins.clear();
	for (TreeRing& r : s_tree_rings)
	{
		r.items.clear();
		_RELEASE(r.srv);
		_RELEASE(r.buf);
		r.bound = -1;
	}
	s_tree_tried = false;
}

void dsgraph_tree_ring_restart()
{
	ring().cursor = TREE_RING; // a new command list's first map must discard
	ring().bound = -1;
}
