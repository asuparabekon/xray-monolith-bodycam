#pragma once

#include "xr_ioc_cmd.h"

// settable for the session, never written to user.ltx
class CCC_SvpVolatileFloat final : public CCC_Float
{
public:
	CCC_SvpVolatileFloat(LPCSTR name, float* value, float minimum, float maximum) : CCC_Float(name, value, minimum, maximum) {}

	void Save(IWriter*) override {}
};
