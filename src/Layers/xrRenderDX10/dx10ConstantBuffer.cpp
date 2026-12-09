#include "stdafx.h"
#include "dx10ConstantBuffer.h"

#include "dx10BufferUtils.h"
#include "../xrRender/dxRenderDeviceRender.h"

dx10ConstantBuffer::~dx10ConstantBuffer()
{
	if (Device.m_pRender && DEV)
		DEV->_DeleteConstantBuffer(this);
	//	Flush();
	for (Slot& s : m_slot)
	{
		_RELEASE(s.buffer);
		xr_free(s.data);
	}
}

dx10ConstantBuffer::dx10ConstantBuffer(ID3DShaderReflectionConstantBuffer* pTable)
{
	D3D_SHADER_BUFFER_DESC Desc;

	CHK_DX(pTable->GetDesc(&Desc));

	m_strBufferName._set(Desc.Name);
	m_eBufferType = Desc.Type;
	m_uiBufferSize = Desc.Size;

	//	Fill member list with variable descriptions
	m_MembersList.resize(Desc.Variables);
	m_MembersNames.resize(Desc.Variables);
	for (u32 i = 0; i < Desc.Variables; ++i)
	{
		ID3DShaderReflectionVariable* pVar;
		ID3DShaderReflectionType* pType;

		D3D_SHADER_VARIABLE_DESC var_desc;

		pVar = pTable->GetVariableByIndex(i);
		VERIFY(pVar);
		pType = pVar->GetType();
		VERIFY(pType);
		pType->GetDesc(&m_MembersList[i]);
		//	Buffers with the same layout can contain totally different members
		CHK_DX(pVar->GetDesc(&var_desc));
		m_MembersNames[i] = var_desc.Name;
	}

	m_uiMembersCRC = crc32(&m_MembersList[0], Desc.Variables * sizeof(m_MembersList[0]));

	Slot& s = m_slot[render_context::IMMEDIATE];
	R_CHK(dx10BufferUtils::CreateConstantBuffer(&s.buffer, Desc.Size));
	VERIFY(s.buffer);
	s.data = xr_malloc(Desc.Size);
	VERIFY(s.data);
}

void dx10ConstantBuffer::RecorderSeed()
{
	const Slot& from = m_slot[render_context::IMMEDIATE];
	Slot& s = m_slot[render_context::RECORDER];
	if (!s.buffer)
	{
		R_CHK(dx10BufferUtils::CreateConstantBuffer(&s.buffer, m_uiBufferSize));
		s.data = xr_malloc(m_uiBufferSize);
	}
	CopyMemory(s.data, from.data, m_uiBufferSize);
	s.changed = true; // its GPU buffer holds an older recording's data
	s.touched = false;
	s.lines.assign((m_uiBufferSize / lineSize + 63) / 64, 0);
}

void dx10ConstantBuffer::RecorderTake(xr_vector<u8>& data, xr_vector<u64>& lines)
{
	Slot& s = m_slot[render_context::RECORDER];
	data.assign((const u8*)s.data, (const u8*)s.data + m_uiBufferSize);
	lines = s.lines;
	std::fill(s.lines.begin(), s.lines.end(), 0);
	s.touched = false;
}

void dx10ConstantBuffer::RecorderCopyBack(const u8* data, const u64* lines)
{
	Slot& to = m_slot[render_context::IMMEDIATE];
	const u32 count = (m_uiBufferSize + lineSize - 1) / lineSize;
	for (u32 line = 0; line < count; ++line)
		if (lines[line >> 6] >> (line & 63) & 1)
		{
			const u32 at = line * lineSize;
			CopyMemory((u8*)to.data + at, data + at, _min(lineSize, m_uiBufferSize - at));
		}
	to.changed = true;
}

bool dx10ConstantBuffer::Similar(dx10ConstantBuffer& _in)
{
	if (m_strBufferName._get() != _in.m_strBufferName._get())
		return false;

	if (m_eBufferType != _in.m_eBufferType)
		return false;

	if (m_uiMembersCRC != _in.m_uiMembersCRC)
		return false;

	if (m_MembersList.size() != _in.m_MembersList.size())
		return false;

	if (memcmp(&m_MembersList[0], &_in.m_MembersList[0], m_MembersList.size() * sizeof(m_MembersList[0])))
		return false;

	VERIFY(m_MembersNames.size() == _in.m_MembersNames.size());

	int iMemberNum = m_MembersNames.size();
	for (int i = 0; i < iMemberNum; ++i)
	{
		if (m_MembersNames[i].c_str() != _in.m_MembersNames[i].c_str())
			return false;
	}

	return true;
}

void dx10ConstantBuffer::Flush()
{
    extern int ps_r__svp_stats;
    if (ps_r__svp_stats) ++svp_counters.cb_flush;
    Slot& s = slot();
    if (s.changed)
    {
        if (ps_r__svp_stats) ++svp_counters.cb_flush_map;
        void    *pData;
#ifdef USE_DX11
        D3D11_MAPPED_SUBRESOURCE    pSubRes;
        CHK_DX(RContext()->Map(s.buffer, 0, D3D_MAP_WRITE_DISCARD, 0, &pSubRes));
        pData = pSubRes.pData;
#else
        CHK_DX(m_pBuffer->Map(D3D_MAP_WRITE_DISCARD, 0, &pData));
#endif
        VERIFY(pData);
        VERIFY(s.data);
        CopyMemory(pData, s.data, m_uiBufferSize);
#ifdef USE_DX11
        RContext()->Unmap(s.buffer, 0);
#else
        m_pBuffer->Unmap();
#endif
        s.changed = false;
    }
}
