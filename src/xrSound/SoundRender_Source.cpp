#include "stdafx.h"
#pragma hdrstop

#include "soundrender_core.h"
#include "soundrender_source.h"

CSoundRender_Source::CSoundRender_Source()
{
	fTimeTotal = 0.f;
	dwBytesTotal = 0;
	m_wformat = {};
	m_file_rate = 0;
	m_fMinDist = 1.f;
	m_fMaxDist = 300.f;
	m_fMaxAIDist = 300.f;
	m_fBaseVolume = 1.f;
	m_uGameType = 0;
	fname = 0;
	CAT.table = 0;
	CAT.size = 0;
}

CSoundRender_Source::~CSoundRender_Source()
{
	unload();
}

