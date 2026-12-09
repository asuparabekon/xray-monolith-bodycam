#pragma once

#include <array>
#include <d3d11.h>
#include <wrl/client.h>

namespace scope_vslr
{
// GPU timestamps of a pass, read back a few frames late so the CPU never waits. begin() writes mark 0,
// end() the last mark; Values are CPU numbers of the same pass, summed once its GPU times arrive.
template <unsigned Marks, unsigned Values = 0>
class Timing
{
public:
	struct Totals
	{
		unsigned passes = 0;
		std::array<double, Marks - 1> gpu_ms{}; // between consecutive marks
		std::array<double, Values> values{};
	};

	bool create(ID3D11Device* device)
	{
		D3D11_QUERY_DESC disjoint{ D3D11_QUERY_TIMESTAMP_DISJOINT, 0 };
		D3D11_QUERY_DESC timestamp{ D3D11_QUERY_TIMESTAMP, 0 };
		for (Slot& slot : slots_)
		{
			if (FAILED(device->CreateQuery(&disjoint, slot.disjoint.GetAddressOf())))
				return false;
			for (Query& query : slot.marks)
				if (FAILED(device->CreateQuery(&timestamp, query.GetAddressOf())))
					return false;
		}
		return true;
	}

	void begin(ID3D11DeviceContext* context)
	{
		collect(context);
		// A slot still in flight after a full ring is skipped rather than reissued.
		open_ = !slots_[current_].pending;
		if (!open_)
			return;
		context->Begin(slots_[current_].disjoint.Get());
		context->End(slots_[current_].marks[0].Get());
	}

	void mark(ID3D11DeviceContext* context, unsigned mark)
	{
		if (open_)
			context->End(slots_[current_].marks[mark].Get());
	}

	void end(ID3D11DeviceContext* context, const std::array<double, Values>& values = {})
	{
		if (!open_)
			return;
		Slot& slot = slots_[current_];
		context->End(slot.marks[Marks - 1].Get());
		context->End(slot.disjoint.Get());
		slot.values = values;
		slot.pending = true;
		current_ = (current_ + 1) % slots_.size();
		open_ = false;
	}

	// Moves completed passes into the totals and returns them, leaving the totals empty.
	Totals take(ID3D11DeviceContext* context)
	{
		collect(context);
		const Totals result = totals_;
		totals_ = {};
		return result;
	}

private:
	using Query = Microsoft::WRL::ComPtr<ID3D11Query>;
	struct Slot
	{
		Query disjoint;
		std::array<Query, Marks> marks;
		std::array<double, Values> values{};
		bool pending = false;
	};

	void collect(ID3D11DeviceContext* context)
	{
		for (Slot& slot : slots_)
		{
			if (!slot.pending)
				continue;
			D3D11_QUERY_DATA_TIMESTAMP_DISJOINT clock;
			if (context->GetData(slot.disjoint.Get(), &clock, sizeof(clock), D3D11_ASYNC_GETDATA_DONOTFLUSH) != S_OK)
				continue;
			std::array<UINT64, Marks> ticks;
			bool complete = true;
			for (unsigned i = 0; i < Marks; ++i)
				complete =
					complete && context->GetData(slot.marks[i].Get(), &ticks[i], sizeof(UINT64), D3D11_ASYNC_GETDATA_DONOTFLUSH) == S_OK;
			if (!complete)
				continue;
			slot.pending = false;
			if (clock.Disjoint || !clock.Frequency)
				continue;
			const double ms = 1000.0 / double(clock.Frequency);
			totals_.passes += 1;
			for (unsigned i = 1; i < Marks; ++i)
				totals_.gpu_ms[i - 1] += double(ticks[i] - ticks[i - 1]) * ms;
			for (unsigned i = 0; i < Values; ++i)
				totals_.values[i] += slot.values[i];
		}
	}

	std::array<Slot, 4> slots_;
	unsigned current_ = 0;
	bool open_ = false;
	Totals totals_;
};
}
