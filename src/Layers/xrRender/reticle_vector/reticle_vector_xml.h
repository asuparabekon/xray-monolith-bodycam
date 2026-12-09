// The XML of a reticle drawing, read by the engine's TinyXML. The read is its own file because xrCore (which
// TinyXML needs) builds without C++ exceptions and the reticle build uses them.
#pragma once

#include <cstring>
#include <string>
#include <utility>
#include <vector>

namespace reticle_vector
{
struct XmlElement
{
	std::string name;
	std::vector<std::pair<std::string, std::string>> attributes;
	std::string text; // the first child's text, when it is text
	std::vector<XmlElement> children; // elements only

	// null when the element does not have it
	const char* attribute(const char* key) const
	{
		for (const auto& a : attributes)
			if (a.first == key)
				return a.second.c_str();
		return nullptr;
	}
};

// The document's root element; false with `error` set when the text is not well-formed XML. Recursive: bound the
// nesting before calling.
bool ReadXml(const std::string& text, XmlElement& root, std::string& error);
}
