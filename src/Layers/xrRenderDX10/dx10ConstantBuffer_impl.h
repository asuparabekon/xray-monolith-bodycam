#ifndef	dx10ConstantBuffer_impl_included
#define	dx10ConstantBuffer_impl_included
#pragma once

IC void dx10ConstantBuffer::Written(u32 offset, u32 bytes)
{
	render_context* ctx = g_render_ctx;
	if (ctx->index == render_context::IMMEDIATE || !bytes)
		return;
	Slot& s = m_slot[ctx->index];
	if (!s.touched)
	{
		s.touched = true;
		ctx->touched->push_back(this);
	}
	for (u32 line = offset / lineSize, last = (offset + bytes - 1) / lineSize; line <= last; ++line)
		s.lines[line >> 6] |= u64(1) << (line & 63);
}

IC Fvector4* dx10ConstantBuffer::Access(u16 offset, u32 bytes)
{
	//	TODO: DX10: Implement code which will check if set actually changes code.
	Slot& s = slot();
	s.changed = true;
	Written(offset, bytes);

	//	Check buffer size in client code: don't know if actual data will cross
	//	buffer boundaries.
	VERIFY(offset<(int)m_uiBufferSize);
	BYTE* res = ((BYTE*)s.data) + offset;
	return (Fvector4*)res;
}

IC void dx10ConstantBuffer::set(R_constant* C, R_constant_load& L, const Fmatrix& A)
{
	VERIFY(RC_float == C->type);
	//	TEST
	//return;

	//Fvector4*	it	= c_f.access	(L.index);
	const u32 rows = L.cls == RC_2x4 ? 2 : L.cls == RC_3x4 ? 3 : 4;
	Fvector4* it = Access(L.index, rows * lineSize);
	switch (L.cls)
	{
	case RC_2x4:
		//c_f.dirty			(L.index,L.index+2);
		VERIFY(u32((u32)L.index+2*lineSize) <= m_uiBufferSize);
		it[0].set(A._11, A._21, A._31, A._41);
		it[1].set(A._12, A._22, A._32, A._42);
		break;
	case RC_3x4:
		//c_f.dirty			(L.index,L.index+3);
		VERIFY(u32((u32)L.index+3*lineSize) <= m_uiBufferSize);
		it[0].set(A._11, A._21, A._31, A._41);
		it[1].set(A._12, A._22, A._32, A._42);
		it[2].set(A._13, A._23, A._33, A._43);
		break;
	case RC_4x4:
		//c_f.dirty			(L.index,L.index+4);
		VERIFY(u32((u32)L.index+4*lineSize) <= m_uiBufferSize);
		it[0].set(A._11, A._21, A._31, A._41);
		it[1].set(A._12, A._22, A._32, A._42);
		it[2].set(A._13, A._23, A._33, A._43);
		it[3].set(A._14, A._24, A._34, A._44);
		break;
	default:
#ifdef DEBUG
		Debug.fatal		(DEBUG_INFO,"Invalid constant run-time-type for '%s'",*C->name);
#else
		NODEFAULT;
#endif
	}
}

IC void dx10ConstantBuffer::set(R_constant* C, R_constant_load& L, const Fvector4& A)
{
	VERIFY(RC_float == C->type);
	VERIFY(RC_1x4 == L.cls || RC_1x3 == L.cls || RC_1x2 == L.cls || RC_1x1 == L.cls);
	//Fvector4*	it	= Access(L.index);
	//it->set	(A);

	size_t count = 4;
	switch (L.cls)
	{
	case RC_1x1:
		count = 1;
		break;
	case RC_1x2:
		count = 2;
		break;
	case RC_1x3:
		count = 3;
		break;
	case RC_1x4:
		count = 4;
		break;
	default:
		break;
	}

	float* it = (float*)Access(L.index, u32(count * sizeof(float)));
	VERIFY(u32((u32)L.index+count*sizeof(float)) <= m_uiBufferSize);
	CopyMemory(it, &A[0], count*sizeof(float));

	//c_f.access	(L.index)->set	(A);
	//c_f.dirty	(L.index,L.index+1);
}

IC void dx10ConstantBuffer::set(R_constant* C, R_constant_load& L, float A)
{
	VERIFY(RC_float == C->type);
	VERIFY(RC_1x1 == L.cls);
	float* it = (float*)Access(L.index, sizeof(float));
	VERIFY(u32((u32)L.index+sizeof(float)) <= m_uiBufferSize);
	*it = A;

	//c_f.access	(L.index)->set	(A);
	//c_f.dirty	(L.index,L.index+1);
}

IC void dx10ConstantBuffer::set(R_constant* C, R_constant_load& L, int A)
{
	VERIFY(RC_int == C->type);
	VERIFY(RC_1x1 == L.cls);
	int* it = (int*)Access(L.index, sizeof(int));
	VERIFY(u32((u32)L.index+sizeof(int)) <= m_uiBufferSize);
	*it = A;

	//c_f.access	(L.index)->set	(A);
	//c_f.dirty	(L.index,L.index+1);
}

IC void dx10ConstantBuffer::seta(R_constant* C, R_constant_load& L, u32 e, const Fmatrix& A)
{
	//	TEST
	//return;
	VERIFY(RC_float == C->type);
	u32 base;
	Fvector4* it;
	switch (L.cls)
	{
	case RC_2x4:
		//base				= L.index + 2*e;
		//it					= c_f.access	(base);
		//c_f.dirty			(base,base+2);
		base = (u32)L.index + 2 * lineSize * e;
		it = Access((u16)base, 2 * lineSize);
		VERIFY((base+2*lineSize) <= m_uiBufferSize);
		it[0].set(A._11, A._21, A._31, A._41);
		it[1].set(A._12, A._22, A._32, A._42);
		break;
	case RC_3x4:
		//base				= L.index + 3*e;
		//it					= c_f.access	(base);
		//c_f.dirty			(base,base+3);
		base = (u32)L.index + 3 * lineSize * e;
		it = Access((u16)base, 3 * lineSize);
		VERIFY((base+3*lineSize) <= m_uiBufferSize);
		it[0].set(A._11, A._21, A._31, A._41);
		it[1].set(A._12, A._22, A._32, A._42);
		it[2].set(A._13, A._23, A._33, A._43);
		break;
	case RC_4x4:
		//base				= L.index + 4*e;
		//it					= c_f.access	(base);
		//c_f.dirty			(base,base+4);
		base = (u32)L.index + 4 * lineSize * e;
		it = Access((u16)base, 4 * lineSize);
		VERIFY((base+4*lineSize) <= m_uiBufferSize);
		it[0].set(A._11, A._21, A._31, A._41);
		it[1].set(A._12, A._22, A._32, A._42);
		it[2].set(A._13, A._23, A._33, A._43);
		it[3].set(A._14, A._24, A._34, A._44);
		break;
	default:
#ifdef DEBUG
		Debug.fatal		(DEBUG_INFO,"Invalid constant run-time-type for '%s'",*C->name);
#else
		NODEFAULT;
#endif
	}
}

IC void dx10ConstantBuffer::seta(R_constant* C, R_constant_load& L, u32 e, const Fvector4& A)
{
	//	TEST
	//return;
	VERIFY(RC_float == C->type);
	VERIFY(RC_1x4 == L.cls || RC_1x3 == L.cls || RC_1x2 == L.cls);

	static const u16 lineSize = 4 * sizeof(float);
	u32 base = (u32)L.index + lineSize * e;
	Fvector4* it = Access((u16)base, lineSize);
	VERIFY((base+lineSize) <= m_uiBufferSize);
	it->set(A);

	//u32			base	= L.index + e;
	//c_f.access	(base)->set	(A);
	//c_f.dirty	(base,base+1);
}

IC void dx10ConstantBuffer::set_bytes(R_constant_load& L, const void* data, u32 bytes)
{
	VERIFY((u32)L.index + L.size <= m_uiBufferSize);
	BYTE* it = (BYTE*)Access(L.index, L.size);
	const u32 copied = _min(bytes, L.size);
	CopyMemory(it, data, copied);
	ZeroMemory(it + copied, L.size - copied);
}

IC void* dx10ConstantBuffer::AccessDirect(R_constant_load& L, u32 DataSize)
{
	//	Check buffer size in client code: don't know if actual data will cross
	//	buffer boundaries.
	VERIFY(L.index<(int)m_uiBufferSize);
	Slot& s = slot();
	BYTE* res = ((BYTE*)s.data) + L.index;

	if ((u32)L.index + DataSize <= m_uiBufferSize)
	{
		s.changed = true;
		Written(L.index, DataSize);
		return res;
	}
	else return 0;
}

#endif	//	dx10ConstantBuffer_impl_included
