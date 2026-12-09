#ifndef	dx10ConstantBuffer_included
#define	dx10ConstantBuffer_included
#pragma once

#include "../xrRender/render_context.h"

struct R_constant;
struct R_constant_load;

class dx10ConstantBuffer : public xr_resource_named
{
public:
	dx10ConstantBuffer(ID3DShaderReflectionConstantBuffer* pTable);
	~dx10ConstantBuffer();

	bool Similar(dx10ConstantBuffer& _in);
	ID3DBuffer* GetBuffer() { return slot().buffer; }

	void Flush();
	bool IsChanged() const { return slot().changed; }

	u32 GetSize() const { return m_uiBufferSize; }
	const void* GetData() const { return slot().data; }
	void MarkFlushed() { slot().changed = false; }

	// recorder copy: seeded from the immediate copy when recording forks; at the end of each list the lines it
	// wrote are taken (RecorderTake) and later written into the immediate copy when the list executes
	void RecorderSeed();
	void RecorderTake(xr_vector<u8>& data, xr_vector<u64>& lines);
	void RecorderCopyBack(const u8* data, const u64* lines);

	//	Set copy data into constant buffer
	//	Plain buffer member
	void set(R_constant* C, R_constant_load& L, const Fmatrix& A);
	void set(R_constant* C, R_constant_load& L, const Fvector4& A);
	void set(R_constant* C, R_constant_load& L, float A);
	void set(R_constant* C, R_constant_load& L, int A);
	//	Array buffer member
	void seta(R_constant* C, R_constant_load& L, u32 e, const Fmatrix& A);
	void seta(R_constant* C, R_constant_load& L, u32 e, const Fvector4& A);
	//	Raw bytes over the declared size, the tail past the data is zeroed
	void set_bytes(R_constant_load& L, const void* data, u32 bytes);

	void* AccessDirect(R_constant_load& L, u32 DataSize);

private:
	Fvector4* Access(u16 offset, u32 bytes);
	void Written(u32 offset, u32 bytes);

private:
	shared_str m_strBufferName;
	D3D_CBUFFER_TYPE m_eBufferType;

	//	Buffer data description
	u32 m_uiMembersCRC;
	xr_vector<D3D_SHADER_TYPE_DESC> m_MembersList;
	xr_vector<shared_str> m_MembersNames;

	u32 m_uiBufferSize; //	Cache buffer size for debug validation
	// one GPU buffer, CPU shadow and dirty flag per render context (render_context::index)
	struct Slot
	{
		ID3DBuffer* buffer = nullptr;
		void* data = nullptr;
		bool changed = true;
		bool touched = false; // recorder copy written since its last list ended
		xr_vector<u64> lines; // recorder copy: 16-byte lines written since its last list ended
	};
	mutable Slot m_slot[render_context::COUNT];
	// the calling thread's copy; a buffer created after the recorder was seeded (a shader first used while
	// recording) seeds its recorder copy on first use
	Slot& slot() const
	{
		Slot& s = m_slot[g_render_ctx->index];
		if (!s.data)
			const_cast<dx10ConstantBuffer*>(this)->RecorderSeed();
		return s;
	}

	static const u32 lineSize = sizeof(Fvector4);

	//	Never try to copy objects of this class due to the pointer and autoptr members
	dx10ConstantBuffer(const dx10ConstantBuffer&);
	dx10ConstantBuffer& operator=(dx10ConstantBuffer&);
};

typedef resptr_core<dx10ConstantBuffer, resptr_base<dx10ConstantBuffer>> ref_cbuffer;

#endif	//	dx10ConstantBuffer_included
