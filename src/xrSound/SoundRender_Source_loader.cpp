#include "stdafx.h"
#pragma hdrstop

#include <msacm.h>

#include "SoundRender_Core.h"
#include "SoundRender_Source.h"
#include "SoundRender_Pcm.h"

#include <memory>
#include <mutex>

int ov_seek_func(void* datasource, s64 offset, int whence)
{
	IReader* reader = static_cast<IReader*>(datasource);
	s64 base = 0;
	switch (whence)
	{
	case SEEK_SET:
		break;
	case SEEK_CUR:
		base = reader->tell();
		break;
	case SEEK_END:
		base = reader->length();
		break;
	default:
		return -1;
	}
	if (offset < -base || offset > s64(reader->length()) - base)
		return -1;
	reader->seek(int(base + offset));
	return 0;
}

size_t ov_read_func(void* ptr, size_t size, size_t nmemb, void* datasource)
{
	if (!size || !nmemb)
		return 0;
	IReader* reader = static_cast<IReader*>(datasource);
	const size_t available = reader->elapsed() > 0 ? size_t(reader->elapsed()) : 0;
	const size_t count = (std::min)(available / size, nmemb);
	reader->r(ptr, int(count * size));
	return count;
}

int ov_close_func(void* datasource)
{
	return 0;
}

long ov_tell_func(void* datasource)
{
	return ((IReader*)datasource)->tell();
}

// Every source plays at this rate: the mixer's (Steam Audio's kRate). A file at another rate is resampled as it is
// decoded; the stock path and Steam Audio both get 44.1 kHz.
constexpr u32 kOutputRate = 44100;

namespace
{
// The resampler of a file rate, made once and shared by every source at that rate.
const SoundRenderPcm::Resampler& ResamplerFor(u32 rate)
{
	static std::mutex mutex;
	static xr_map<u32, std::unique_ptr<SoundRenderPcm::Resampler>> made;
	std::lock_guard<std::mutex> guard(mutex);
	std::unique_ptr<SoundRenderPcm::Resampler>& r = made[rate];
	if (!r)
		r = std::make_unique<SoundRenderPcm::Resampler>(rate, kOutputRate);
	return *r;
}
} // namespace

void CSoundRender_Source::decompress(u32 line, OggVorbis_File* ovf)
{
	VERIFY(ovf);
	const u32 line_size = SoundRender->cache.get_linesize();
	char* dest = (char*)SoundRender->cache.get_dataptr(CAT, line);
	int section = 0;
	const auto seek = [&](uint64_t frame) {
		return ov_pcm_tell(ovf) == ogg_int64_t(frame) || ov_pcm_seek(ovf, ogg_int64_t(frame)) == 0;
	};
	const auto read = [&](char* output, size_t bytes) { return ov_read(ovf, output, int(bytes), 0, 2, 1, &section); };
	if (m_file_rate == kOutputRate)
		SoundRenderPcm::DecodeLine(dest, line, line_size, dwBytesTotal, m_wformat.nBlockAlign, seek, read);
	else
		ResamplerFor(m_file_rate).DecodeLine(dest, line, line_size, dwBytesTotal, m_wformat.nChannels, seek, read);
}

bool CSoundRender_Source::LoadWave(LPCSTR pName, bool prefetch)
{
	PROF_EVENT("Sound: Load ogg", PROF_CAT(Streaming));
	pname = pName;

	// Load file into memory and parse WAV-format
	OggVorbis_File ovf;
	ov_callbacks ovc = {ov_read_func, ov_seek_func, ov_close_func, ov_tell_func};
	IReader* wave = FS.r_open(pname.c_str());
	if (prefetch && !(wave && wave->length()))
	{
		Msg("! Can't open wave file: %s", pname.c_str());
		if (wave)
			FS.r_close(wave);
		return false;
	}
	R_ASSERT3(wave&&wave->length(), "Can't open wave file:", pname.c_str());
	if (ov_open_callbacks(wave, &ovf, nullptr, 0, ovc) < 0)
	{
		Msg("! Invalid Ogg source: %s", pname.c_str());
		FS.r_close(wave);
		return false;
	}

	vorbis_info* ovi = ov_info(&ovf, -1);
	// verify
	if (prefetch && !ovi)
	{
		Msg("! Invalid source info: %s", pname.c_str());
		ov_clear(&ovf);
		FS.r_close(wave);
		return false;
	}
	R_ASSERT3(ovi, "Invalid source info:", pname.c_str());
	R_ASSERT3(ovi->rate > 0, "Invalid source rate:", pname.c_str());

#ifdef DEBUG
    if (ovi->channels == 2)
    {
        Msg("stereo sound source [%s]", pname.c_str());
    }
#endif // #ifdef DEBUG

	ZeroMemory(&m_wformat, sizeof( WAVEFORMATEX ));

	m_file_rate = u32(ovi->rate);
	m_wformat.nSamplesPerSec = kOutputRate;
	m_wformat.wFormatTag = WAVE_FORMAT_PCM;
	m_wformat.nChannels = u16(ovi->channels);
	m_wformat.wBitsPerSample = 16;

	m_wformat.nBlockAlign = m_wformat.wBitsPerSample / 8 * m_wformat.nChannels;
	m_wformat.nAvgBytesPerSec = m_wformat.nSamplesPerSec * m_wformat.nBlockAlign;

	s64 pcm_total = ov_pcm_total(&ovf, -1);
	dwBytesTotal = u32((m_file_rate == kOutputRate ? u64(pcm_total) : ResamplerFor(m_file_rate).OutFrames(u64(pcm_total))) *
		m_wformat.nBlockAlign);
	fTimeTotal = s_f_def_source_footer + dwBytesTotal / float(m_wformat.nAvgBytesPerSec);

	vorbis_comment* ovm = ov_comment(&ovf, -1);
	if (ovm->comments)
	{
		IReader F(ovm->user_comments[0], ovm->comment_lengths[0]);
		u32 vers = F.r_u32();
		if (vers == 0x0001)
		{
			m_fMinDist = F.r_float();
			m_fMaxDist = F.r_float();
			m_fBaseVolume = 1.0f;
			m_uGameType = F.r_u32();
			m_fMaxAIDist = m_fMaxDist;
		}
		else if (vers == 0x0002)
		{
			m_fMinDist = F.r_float();
			m_fMaxDist = F.r_float();
			m_fBaseVolume = F.r_float();
			m_uGameType = F.r_u32();
			m_fMaxAIDist = m_fMaxDist;
		}
		else if (vers == OGG_COMMENT_VERSION)
		{
			m_fMinDist = F.r_float();
			m_fMaxDist = F.r_float();
			m_fBaseVolume = F.r_float();
			m_uGameType = F.r_u32();
			m_fMaxAIDist = F.r_float();
		} 
		else
		{
			if (Core.isDebug())
			{
				Log("! Invalid ogg-comment version, file: ", pname.c_str());
			}
		}
	}
	else
	{
		if (Core.isDebug())
		{
			Log("! Missing ogg-comment, file: ", pname.c_str());
		}
	}
	if (prefetch && !((m_fMaxAIDist >= 0.1f) && (m_fMaxDist >= 0.1f)))
	{
		Msg("! Invalid max distance: %s", pname.c_str());
		ov_clear(&ovf);
		FS.r_close(wave);
		return false;
	}
	R_ASSERT3((m_fMaxAIDist >= 0.1f) && (m_fMaxDist >= 0.1f), "Invalid max distance.", pname.c_str());

	ov_clear(&ovf);
	FS.r_close(wave);

	return true;
}

bool CSoundRender_Source::load(LPCSTR name, bool prefetch)
{
	string_path fn, N;
	xr_strcpy(N, name);
	strlwr(N);
	if (strext(N)) *strext(N) = 0;

	fname = N;

	strconcat(sizeof(fn), fn, N, ".ogg");
	if (!FS.exist("$level$", fn))
		FS.update_path(fn, "$game_sounds$", fn);

	if (!FS.exist(fn)){ 
		{
			Msg("! Can't find sound '%s'", name);
			FS.update_path(fn, "$game_sounds$", "$no_sound.ogg");
		}
    }

	if (!LoadWave(fn, prefetch))
		return false;
	SoundRender->cache.cat_create(CAT, dwBytesTotal);
	return true;
}

void CSoundRender_Source::unload()
{
	SoundRender->cache.cat_destroy(CAT);
	fTimeTotal = 0.0f;
	dwBytesTotal = 0;
}
