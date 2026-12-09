#pragma once
// Opt-in, bounded diagnostic streams. No capture or file work without -perf_trace.
#include <cstdio>
#include <cstring>
namespace perf_capture
{
inline bool enabled()
{
	static const bool value = strstr(Core.Params, "-perf_trace") != nullptr;
	return value;
}
// CSV file under $app_data_root$, opened on the first row, at most 500000 rows. Not synchronized:
// each stream must have a single writer thread. (A static constexpr row limit member crashes MSVC 14.44 LTCG.)
class stream
{
	FILE* file_ = nullptr;
	unsigned rows_ = 0;
	bool attempted_ = false;
	const char* name_;
	const char* header_;
	char buffer_[65536];

public:
	stream(const char* name, const char* header) : name_(name), header_(header) {}
	~stream()
	{
		if (file_)
			fclose(file_);
	}
	stream(const stream&) = delete;
	stream& operator=(const stream&) = delete;
	void flush()
	{
		if (file_)
			fflush(file_);
	}
	template <class... Args>
	void row(const char* format, Args... args)
	{
		if (!enabled() || rows_ >= 500000)
			return;
		if (!attempted_)
		{
			attempted_ = true;
			string_path path;
			FS.update_path(path, "$app_data_root$", name_);
			file_ = fopen(path, "w");
			if (!file_)
			{
				Msg("! [PERF] Cannot open %s", path);
				return;
			}
			setvbuf(file_, buffer_, _IOFBF, sizeof(buffer_));
			fputs(header_, file_);
		}
		if (!file_)
			return;
		fprintf(file_, format, args...);
		++rows_;
		if (rows_ % 60 == 0)
			fflush(file_);
		if (rows_ == 500000)
		{
			fputs("# record limit reached; capture truncated\n", file_);
			fflush(file_);
		}
	}
};
}
