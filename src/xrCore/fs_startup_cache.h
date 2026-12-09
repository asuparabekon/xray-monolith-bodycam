#pragma once
#include <map>
#include <string>
#include <vector>

// A startup-only snapshot of directory enumeration, not a file-index cache.
// Callers still replay every entry through the usual registration/archive path.
namespace fs_startup
{
template <class Entry>
class directory_cache
{
	std::map<std::string, std::vector<Entry>> directories_;
	size_t bytes_ = 0;
	size_t limit_;

public:
	size_t hits = 0;
	explicit directory_cache(size_t limit = 64u * 1024u * 1024u) : limit_(limit) {}
	const std::vector<Entry>* find(const char* path)
	{
		const auto it = directories_.find(path);
		if (it == directories_.end())
			return nullptr;
		++hits;
		return &it->second;
	}
	template <class Iterator>
	void store(const char* path, Iterator begin, Iterator end)
	{
		const size_t count = size_t(end - begin);
		// Include a conservative allowance for map/string/vector bookkeeping.
		const size_t cost = count * sizeof(Entry) + std::char_traits<char>::length(path) + 256;
		if (cost > limit_ - bytes_ || directories_.find(path) != directories_.end())
			return;
		directories_.emplace(std::string(path), std::vector<Entry>(begin, end));
		bytes_ += cost;
	}
	size_t bytes() const { return bytes_; }
	size_t directories() const { return directories_.size(); }
};
}
