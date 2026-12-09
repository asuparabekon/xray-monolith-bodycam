#include "stdafx.h"
#include "reticle_vector_xml.h"
#include "../../../xrXMLParser/xrXMLParser.h"

namespace reticle_vector
{
static void copy_element(const TiXmlElement& from, XmlElement& to)
{
	to.name = from.Value();
	for (const TiXmlAttribute* a = from.FirstAttribute(); a; a = a->Next())
		to.attributes.emplace_back(a->Name(), a->Value());
	if (const char* text = from.GetText())
		to.text = text;
	for (const TiXmlElement* child = from.FirstChildElement(); child; child = child->NextSiblingElement())
	{
		to.children.emplace_back();
		copy_element(*child, to.children.back());
	}
}

bool ReadXml(const std::string& text, XmlElement& root, std::string& error)
{
	TiXmlDocument doc;
	doc.Parse(&doc, text.c_str());
	if (doc.Error() || !doc.RootElement())
	{
		error = doc.Error() ? doc.ErrorDesc() : "no root element";
		return false;
	}
	copy_element(*doc.RootElement(), root);
	return true;
}
}
