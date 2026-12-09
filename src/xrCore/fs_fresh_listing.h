#pragma once
#include <map>
#include <string>
#include <vector>
#include <istream>
#include <cstdint>
#include <cstring>
#include <set>

// Experimental per-launch directory metadata, never an index or asset cache.
// The producer must verify fresh native winners against the current MO2 tree.
namespace fs_startup
{
template <class Entry>
class fresh_listing
{
	std::map<std::string, std::vector<Entry>> dirs_;
	static bool read(std::istream& in, char* p, size_t n) { return bool(in.read(p, std::streamsize(n))); }
	static bool integer(std::istream& in, uint64_t& v, unsigned n)
	{
		unsigned char b[8] = {};
		if (!read(in, reinterpret_cast<char*>(b), n))
			return false;
		v = 0;
		for (unsigned i = 0; i < n; ++i)
			v |= uint64_t(b[i]) << (8 * i);
		return true;
	}
	static bool name_ok(const std::string& s)
	{
		if (s.empty() || s[0] == '.' || s.size() > 255)
			return false;
		for (unsigned char c : s)
			if (c < 32 || c >= 127 || std::strchr("\\/:*?<>|", c))
				return false;
		return true;
	}
	static std::string lower(std::string s)
	{
		for (char& c : s)
			if (c >= 'A' && c <= 'Z')
				c += 'a' - 'A';
		return s;
	}

public:
	size_t hits = 0;
	bool load(std::istream& in, const std::string& nonce, uint64_t now_ms)
	{
		dirs_.clear();
		hits = 0;
		if (nonce.size() != 32 || nonce.find_first_not_of("0123456789abcdef") != std::string::npos)
			return false;
		char header[40];
		uint64_t created, count;
		if (!read(in, header, 40) || std::memcmp(header, "XRFSN001", 8) || std::memcmp(header + 8, nonce.data(), 32) ||
			!integer(in, created, 8) || !integer(in, count, 4) || count > 15000 || created > now_ms || now_ms - created > 120000)
			return false;
		std::map<std::string, std::vector<Entry>> parsed;
		size_t total = 0;
		size_t budget = 0;
		for (uint64_t i = 0; i < count; ++i)
		{
			uint64_t plen, rows;
			if (!integer(in, plen, 2) || !integer(in, rows, 4) || plen < 9 || plen > 900 || rows > 150000 - total)
				return false;
			total += size_t(rows);
			budget += size_t(rows) * sizeof(Entry) + size_t(plen) + 256;
			if (budget > 64u * 1024u * 1024u)
				return false;
			std::string path(size_t(plen), '\0');
			if (!read(in, &path[0], size_t(plen)) || path.compare(0, 9, "gamedata\\") || path.back() != '\\' || path != lower(path))
				return false;
			size_t start = 0;
			while (start < path.size())
			{
				size_t end = path.find('\\', start);
				if (end == std::string::npos || !name_ok(path.substr(start, end - start)))
					return false;
				start = end + 1;
			}
			std::vector<Entry> entries;
			entries.reserve(size_t(rows));
			std::set<std::string> names;
			for (uint64_t j = 0; j < rows; ++j)
			{
				uint64_t dir, size, mtime, n;
				if (!integer(in, dir, 1) || dir > 1 || !integer(in, size, 4) || !integer(in, mtime, 4) || !integer(in, n, 2) || n == 0 ||
					n > 255)
					return false;
				std::string name(size_t(n), '\0');
				if (!read(in, &name[0], size_t(n)) || !name_ok(name) || !names.insert(lower(name)).second)
					return false;
				Entry e = {};
				if (n >= sizeof(e.name))
					return false;
				std::memcpy(e.name, name.data(), size_t(n));
				e.attrib = dir ? 0x10 : 0;
				e.size = decltype(e.size)(size);
				e.time_write = decltype(e.time_write)(mtime);
				entries.push_back(e);
			}
			if (!parsed.emplace(path, std::move(entries)).second)
				return false;
		}
		if (in.peek() != std::char_traits<char>::eof())
			return false;
		dirs_.swap(parsed);
		return true;
	}
	const std::vector<Entry>* find(const char* relative)
	{
		auto it = dirs_.find(relative);
		if (it == dirs_.end())
			return nullptr;
		++hits;
		return &it->second;
	}
	size_t directories() const { return dirs_.size(); }
};
}
