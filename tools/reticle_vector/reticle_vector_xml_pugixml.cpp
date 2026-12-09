// ReadXml (reticle_vector_xml.h) for the command-line tool, with pugixml: the engine reads the XML with its TinyXML
// (reticle_vector_xml.cpp), which needs xrCore. Both give the builder the same tree.
#include "../../src/Layers/xrRender/reticle_vector/reticle_vector_xml.h"
#include "../../src/3rd party/pugixml/pugixml.hpp"

namespace reticle_vector
{
static void copy_element(const pugi::xml_node& from, XmlElement& to)
{
	to.name = from.name();
	for (const auto a : from.attributes())
		to.attributes.emplace_back(a.name(), a.value());
	if (const auto first = from.first_child(); first.type() == pugi::node_pcdata || first.type() == pugi::node_cdata)
		to.text = first.value();
	for (const auto child : from.children())
		if (child.type() == pugi::node_element)
		{
			to.children.emplace_back();
			copy_element(child, to.children.back());
		}
}

bool ReadXml(const std::string& text, XmlElement& root, std::string& error)
{
	pugi::xml_document doc;
	const auto parsed = doc.load_buffer(text.data(), text.size(), pugi::parse_default | pugi::parse_ws_pcdata_single);
	if (!parsed || !doc.document_element())
	{
		error = parsed ? "no root element" : parsed.description();
		return false;
	}
	copy_element(doc.document_element(), root);
	return true;
}
}
