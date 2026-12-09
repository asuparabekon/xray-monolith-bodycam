// The vector reticle build: settings, shapes on the reticle texture, contour orientation, per-cell pieces, the
// shape grid and the atlas layout (reticle_layout.h). Values round half to even.
#include "reticle_vector.h"
#include "reticle_vector_svg.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstring>
#include <map>
#include <limits>
#include <set>
#include <stdexcept>
#include <utility>


namespace reticle_vector
{
namespace
{
const double TOLERANCE = 1e-5; // largest distance of a quadratic from the cubic it replaces, half-squares
const int MAX_PIECES = 4095; // the grid lists hold a 12-bit piece index

// round half to even
long long round_even(double v)
{
	v = std::nearbyint(v);
	const double limit = -double(std::numeric_limits<long long>::min());
	if (!(v >= -limit && v < limit))
		throw Error("reticle value exceeds numeric range");
	return static_cast<long long>(v);
}

std::string number_text(double v)
{
	char buffer[32];
	snprintf(buffer, sizeof(buffer), "%g", v);
	return buffer;
}

bool parse_double(const std::string& text, double& v)
{
	std::string t = strip(text);
	if (!t.empty() && t[0] == '+')
		t.erase(0, 1);
	const auto r = std::from_chars(t.data(), t.data() + t.size(), v);
	return !t.empty() && r.ec == std::errc() && r.ptr == t.data() + t.size();
}

std::vector<std::string> split_list(const std::string& text, char by = ',')
{
	std::vector<std::string> out;
	size_t i = 0;
	while (i <= text.size())
	{
		size_t j = text.find(by, i);
		if (j == std::string::npos)
			j = text.size();
		const std::string v = strip(text.substr(i, j - i));
		if (!v.empty())
			out.push_back(v);
		i = j + 1;
	}
	return out;
}

// --- settings (<texture>.reticle.ini) -----------------------------------------------------------------------

// [section] and key = value lines, both case-insensitive (as the Reticle Editor reads them); ; and # line comments,
// an inline ; after whitespace
using Ini = std::map<std::string, std::map<std::string, std::string>>;

Ini parse_ini(const std::string& text)
{
	Ini ini;
	std::string section;
	size_t i = 0;
	while (i < text.size())
	{
		size_t j = text.find('\n', i);
		if (j == std::string::npos)
			j = text.size();
		std::string line = text.substr(i, j - i);
		i = j + 1;
		if (!line.empty() && line.back() == '\r')
			line.pop_back();
		if (const std::string whole = strip(line); whole.empty() || whole[0] == ';' || whole[0] == '#')
			continue;
		for (size_t k = 1; k < line.size(); ++k)
			if (line[k] == ';' && (line[k - 1] == ' ' || line[k - 1] == '\t'))
			{
				line.resize(k);
				break;
			}
		const std::string stripped = strip(line);
		if (stripped[0] == '[' && stripped.back() == ']')
		{
			section = lower(strip(stripped.substr(1, stripped.size() - 2)));
			ini[section];
			continue;
		}
		const size_t eq = line.find('=');
		if (eq == std::string::npos || section.empty())
			throw Error("settings: line '" + stripped + "' is neither [section] nor key = value");
		ini[section][lower(strip(line.substr(0, eq)))] = strip(line.substr(eq + 1));
	}
	return ini;
}

std::string get(const Ini& ini, const char* section, const char* key, const char* fallback = "")
{
	const auto s = ini.find(section);
	if (s != ini.end())
		if (const auto k = s->second.find(key); k != s->second.end() && !strip(k->second).empty())
			return strip(k->second);
	return fallback;
}

double number(const std::string& text, const std::string& key, double lo, double hi)
{
	double v;
	if (!parse_double(text, v))
		throw Error(key + " '" + text + "': a number from " + number_text(lo) + " to " + number_text(hi));
	if (!(v >= lo && v <= hi))
		throw Error(key + " " + number_text(v) + " is outside " + number_text(lo) + " to " + number_text(hi));
	return v;
}

double finite(const std::string& text, const std::string& key, bool positive)
{
	double v;
	if (!parse_double(text, v))
		throw Error(key + ": enter a number");
	if (!std::isfinite(v) || (positive && v <= 0))
		throw Error(key + ": enter a finite " + (positive ? "positive " : "") + "number");
	return v;
}

// Every key the settings may hold; anything else is an error (a misspelt key must not pass silently)
const std::map<std::string, std::set<std::string>> KEYS{ { "reticle", { "scale", "offset_x", "offset_y" } }, { "illumination", { "colour", "luminance", "brightness_steps", "glow_strength", "glow_size" } },
	{ "fibre", { "strength", "glow_strength", "glow_size" } }, { "holo", { "softness", "level", "ghost_level", "ghost_offset" } },
	{ "mask", { "image", "depth", "size", "eye_shift", "animate" } } };

struct Hologram
{
	double softness = 1.25;
	double level = 0.75;
	double ghost_level = 0;
	double ghost_x = 0;
	double ghost_y = 0;
};

struct Mask
{
	bool present = false;
	std::string image;
	double depth = 1.0;
	double size = 10.0;
	double eye_shift = 0.0;
	double animate = 0.0; // the grain's changes per second, 0 = still
};

// Lengths (ghost offset, mask size and eye shift) are in SVG user units, as the drawing.
struct Settings
{
	double scale = 1; // [reticle] scale: the drawing's size on the sight's reticle area, 2 = twice as large
	double offset_x = 0, offset_y = 0; // [reticle] offset: % of the page width the drawing moves, right and up
	bool drawing_colours = false; // [illumination] colour = drawing
	double luminance = 8;
	double glow_strength = 1;
	double glow_size = 1;
	std::vector<double> steps;
	double fibre = 1;
	double fibre_glow_strength = 1;
	double fibre_glow_size = 1;
	bool holo = false;
	Hologram hologram;
	Mask mask;
};

Settings parse_settings(const std::string& text)
{
	const Ini ini = parse_ini(text);
	for (const auto& [section, keys] : ini)
	{
		const auto known = KEYS.find(section);
		if (known == KEYS.end())
			throw Error("settings: unknown section [" + section + "]");
		for (const auto& kv : keys)
			if (!known->second.count(kv.first))
				throw Error("settings: [" + section + "] has no key '" + kv.first + "'");
	}
	Settings s;
	if (const std::string v = get(ini, "reticle", "scale"); !v.empty())
		s.scale = finite(v, "scale", true);
	s.offset_x = number(get(ini, "reticle", "offset_x", "0"), "offset_x", -50, 50);
	s.offset_y = number(get(ini, "reticle", "offset_y", "0"), "offset_y", -50, 50);
	const std::string colour = lower(get(ini, "illumination", "colour", "sight"));
	if (colour != "sight" && colour != "drawing")
		throw Error("colour '" + colour + "': use sight (the sight's Mark Switch colours) or drawing (the SVG's fills)");
	s.drawing_colours = colour == "drawing";
	s.luminance = number(get(ini, "illumination", "luminance", "8"), "luminance", 0, 64);
	for (const auto& v : split_list(get(ini, "illumination", "brightness_steps")))
		s.steps.push_back(number(v, "brightness_steps", 0, 1));
	if (s.steps.size() > 8)
		throw Error("brightness_steps: at most 8 steps");
	s.fibre = number(get(ini, "fibre", "strength", "1"), "fibre strength", 0, 7.9);
	s.fibre_glow_strength = number(get(ini, "fibre", "glow_strength", "1"), "fibre glow_strength", 0, 7.9);
	s.fibre_glow_size = number(get(ini, "fibre", "glow_size", "1"), "fibre glow_size", 0.25, 4);
	s.glow_strength = number(get(ini, "illumination", "glow_strength", "1"), "glow_strength", 0, 7.9);
	s.glow_size = number(get(ini, "illumination", "glow_size", "1"), "glow_size", 0.25, 4);
	s.holo = ini.count("holo") != 0;
	struct Range
	{
		const char* key;
		double lo, hi;
		double Hologram::* field;
	};
	static const Range RANGES[] = { { "softness", 1, 4, &Hologram::softness }, { "level", 0.05, 2.5, &Hologram::level },
		{ "ghost_level", 0, 0.5, &Hologram::ghost_level } };
	for (const auto& r : RANGES)
		if (const std::string text = get(ini, "holo", r.key); !text.empty())
			s.hologram.*r.field = number(text, r.key, r.lo, r.hi);
	const auto offset = split_list(get(ini, "holo", "ghost_offset"));
	if (!offset.empty())
	{
		if (offset.size() != 2)
			throw Error("ghost_offset: two numbers, x and y, e.g. 3, -2");
		s.hologram.ghost_x = finite(offset[0], "ghost_offset", false);
		s.hologram.ghost_y = finite(offset[1], "ghost_offset", false);
	}
	if (ini.count("mask"))
	{
		if (!s.holo)
			throw Error("[mask] is the grain of a hologram; add a [holo] section");
		s.mask.present = true;
		s.mask.image = get(ini, "mask", "image");
		if (s.mask.image.empty())
			throw Error("[mask] image, the grain .dds, is missing");
		if (const std::string v = get(ini, "mask", "depth"); !v.empty())
			s.mask.depth = number(v, "mask depth", 0, 1);
		if (const std::string v = get(ini, "mask", "size"); !v.empty())
			s.mask.size = finite(v, "mask size", true);
		if (const std::string v = get(ini, "mask", "eye_shift"); !v.empty())
			s.mask.eye_shift = finite(v, "mask eye_shift", false);
		if (const std::string v = get(ini, "mask", "animate"); !v.empty())
			s.mask.animate = number(v, "mask animate", 0, 15.9);
	}
	return s;
}

// --- shapes on the reticle texture ---------------------------------------------------------------------------

using Quad = std::array<Point, 3>; // a quadratic curve: start, control, end
using QContour = std::vector<Quad>;

// a drawn shape for one Mark Switch mark, before it is cut into pieces
struct Shape
{
	int role, mark;
	bool sfp, dial; // a dial part keeps its size too
	std::array<int, 3> colour;
	std::vector<Contour> contours; // half-squares from the centre, y down
	std::string source; // the SVG element, for messages
	std::string name;
	double opacity;
	int replaced_marks = 0;
};

// The SVG page fills the sight's reticle area (3DSS places its centre): the page centre is the bore centre and its
// half-width 1. The drawing moves by the offset, then grows by `scale` about the centre. A shape in several Mark
// Switch marks becomes one shape per mark.
std::vector<Shape> reticle_shapes(const SvgReticle& svg, const Settings& s)
{
	const auto& vb = svg.view_box;
	const double k = 2 * s.scale / vb[2];
	const Point origin{ vb[0] + vb[2] / 2 - s.offset_x / 100 * vb[2], vb[1] + vb[3] / 2 + s.offset_y / 100 * vb[2] };
	std::vector<Shape> shapes;
	for (const auto& sh : svg.shapes)
	{
		std::vector<Contour> contours = sh.contours;
		for (auto& c : contours)
			for (auto& seg : c)
				for (int j = 0; j < seg.points(); ++j)
					seg.p[j] = { (seg.p[j][0] - origin[0]) * k, (seg.p[j][1] - origin[1]) * k };
		static const std::map<std::string, int> ROLES{ { "illum", RETICLE_ROLE_ILLUM }, { "colour", RETICLE_ROLE_COLOUR }, { "fibre", RETICLE_ROLE_FIBRE } };
		const int role = ROLES.at(sh.role);
		for (int mark : sh.marks.empty() ? std::vector<int>{ 0 } : sh.marks)
			shapes.push_back({ role, mark, sh.sfp || sh.dial, sh.dial, sh.colour, contours, sh.source, sh.name, sh.opacity });
	}
	// Names match in the selected mark, independent of geometry. A common shape participates in every mark.
	std::map<std::string, std::vector<size_t>> named;
	for (size_t i = 0; i < shapes.size(); ++i)
		if (!shapes[i].name.empty() && shapes[i].role != RETICLE_ROLE_FIBRE)
			named[shapes[i].name].push_back(i);
	for (const auto& entry : named)
		for (const size_t i : entry.second)
		{
			auto& sh = shapes[i];
			for (const size_t j : entry.second)
			{
				const auto& other = shapes[j];
				if (i == j || (sh.mark && other.mark && sh.mark != other.mark))
					continue;
				if (sh.role == other.role)
					throw Error(sh.source + ": ambiguous shape name '" + sh.name + "' within the same role and mark");
				if (sh.role == RETICLE_ROLE_COLOUR)
					sh.replaced_marks |= other.mark ? (1 << (other.mark - 1)) : 0x7fff;
			}
		}
	return shapes;
}

// --- geometry ----------------------------------------------------------------------------------------------

Point add(const Point& a, const Point& b)
{
	return { a[0] + b[0], a[1] + b[1] };
}
Point sub(const Point& a, const Point& b)
{
	return { a[0] - b[0], a[1] - b[1] };
}
Point mul(const Point& a, double k)
{
	return { a[0] * k, a[1] * k };
}
Point div(const Point& a, double k)
{
	return { a[0] / k, a[1] / k };
}
double norm(const Point& a)
{
	return std::sqrt(a[0] * a[0] + a[1] * a[1]);
}

void cubic_quads(const Point& p0, const Point& c0, const Point& c1, const Point& p1, int depth, QContour& out)
{
	const Point d = sub(add(sub(p1, mul(c1, 3.0)), mul(c0, 3.0)), p0); // p1 - 3 c1 + 3 c0 - p0
	const double error = std::sqrt(3.0) / 36 * norm(d);
	if (error <= TOLERANCE || depth >= 12)
	{
		out.push_back({ p0, div(sub(sub(mul(add(c0, c1), 3.0), p0), p1), 4), p1 });
		return;
	}
	const Point a = div(add(p0, c0), 2);
	const Point b = div(add(c0, c1), 2);
	const Point c = div(add(c1, p1), 2);
	const Point dd = div(add(a, b), 2);
	const Point e = div(add(b, c), 2);
	const Point m = div(add(dd, e), 2);
	cubic_quads(p0, a, dd, m, depth + 1, out);
	cubic_quads(m, e, c, p1, depth + 1, out);
}

QContour quads_of(const Contour& c)
{
	QContour out;
	for (const auto& s : c)
	{
		if (s.kind == 'L')
			out.push_back({ s.p[0], div(add(s.p[0], s.p[1]), 2), s.p[1] });
		else if (s.kind == 'Q')
			out.push_back({ s.p[0], s.p[1], s.p[2] });
		else
			cubic_quads(s.p[0], s.p[1], s.p[2], s.p[3], 0, out);
	}
	return out;
}

Point bezier(const Quad& q, double t)
{
	return add(q[0], mul(add(mul(sub(q[1], q[0]), 2.0), mul(add(sub(q[0], mul(q[1], 2.0)), q[2]), t)), t));
}

std::vector<Point> polyline(const QContour& c, int n)
{
	std::vector<Point> pts;
	for (const auto& q : c)
		for (int j = 0; j < n; ++j)
			pts.push_back(bezier(q, j * (1.0 / n)));
	return pts;
}

int winding(const Point& point, const std::vector<std::vector<Point>>& polygons)
{
	int w = 0;
	for (const auto& poly : polygons)
		for (size_t i = 0; i < poly.size(); ++i)
		{
			const Point& a = poly[i];
			const Point& b = poly[(i + 1) % poly.size()];
			const bool up = a[1] <= point[1] && b[1] > point[1];
			const bool down = a[1] > point[1] && b[1] <= point[1];
			const double cross = (b[0] - a[0]) * (point[1] - a[1]) - (point[0] - a[0]) * (b[1] - a[1]);
			w += (up && cross > 0) ? 1 : 0;
			w -= (down && cross < 0) ? 1 : 0;
		}
	return w;
}

// The filled side (nonzero, over all of the shape's contours) on the left. A contour takes its side from the
// first of its segments with fill on exactly one side, probed closer and closer so a thin shape is not taken for
// a gap. A contour with fill on both sides all round (inside another contour of the shape) or on neither (no area)
// is no boundary: it is left out and counted in `dropped`.
std::vector<QContour> oriented(const std::vector<QContour>& contours, int& dropped)
{
	std::vector<std::vector<Point>> polygons;
	for (const auto& c : contours)
		polygons.push_back(polyline(c, 16));
	std::vector<QContour> out;
	for (const auto& c : contours)
	{
		double x0 = c[0][0][0];
		double x1 = x0;
		double y0 = c[0][0][1];
		double y1 = y0;
		for (const auto& p : c)
			for (const auto& v : p)
			{
				x0 = std::min(x0, v[0]);
				x1 = std::max(x1, v[0]);
				y0 = std::min(y0, v[1]);
				y1 = std::max(y1, v[1]);
			}
		const double span = std::max(std::max(x1 - x0, y1 - y0), 1e-6);
		int side = 0; // 1 filled on the left, -1 on the right
		for (size_t k = 0; k < c.size() && !side; ++k)
		{
			const Quad& q = c[k];
			const Point tangent = sub(q[2], q[0]);
			if (norm(tangent) == 0)
				continue;
			const Point mid = bezier(q, 0.5);
			const Point normal = div(Point{ -tangent[1], tangent[0] }, norm(tangent));
			for (double d = span * 1e-4; d >= span * 1e-10 && !side; d *= 0.01)
			{
				const bool left = winding(add(mid, mul(normal, d)), polygons) != 0;
				const bool right = winding(sub(mid, mul(normal, d)), polygons) != 0;
				if (left != right)
					side = left ? 1 : -1;
			}
		}
		if (side > 0)
			out.push_back(c);
		else if (side < 0)
		{
			QContour r;
			for (auto it = c.rbegin(); it != c.rend(); ++it)
				r.push_back({ (*it)[2], (*it)[1], (*it)[0] });
			out.push_back(r);
		}
		else
			++dropped;
	}
	return out;
}

// --- pieces per grid cell ------------------------------------------------------------------------------------

const double EPS = 1e-9;

std::pair<Quad, Quad> split_quad(const Quad& q, double t)
{
	const Point ab = add(q[0], mul(sub(q[1], q[0]), t));
	const Point bc = add(q[1], mul(sub(q[2], q[1]), t));
	const Point p = add(ab, mul(sub(bc, ab), t));
	return { Quad{ q[0], ab, p }, Quad{ p, bc, q[2] } };
}

std::vector<double> crossings(const Quad& q, int axis, double value)
{
	const double a = q[0][axis] - 2 * q[1][axis] + q[2][axis];
	const double b = 2 * (q[1][axis] - q[0][axis]);
	const double c = q[0][axis] - value;
	std::vector<double> roots;
	if (std::abs(a) < EPS)
	{
		if (std::abs(b) >= EPS)
			roots.push_back(-c / b);
	}
	else
	{
		const double d = b * b - 4 * a * c;
		if (d < 0)
			return {};
		const double s = std::sqrt(d);
		roots = { (-b - s) / (2 * a), (-b + s) / (2 * a) };
	}
	std::vector<double> out;
	for (double t : roots)
		if (EPS < t && t < 1 - EPS)
			out.push_back(t);
	return out;
}

struct Line
{
	int axis;
	double value;
};

std::vector<Quad> pieces_of(const Quad& q, const std::vector<Line>& lines)
{
	std::set<double> ts;
	for (const auto& l : lines)
		for (double t : crossings(q, l.axis, l.value))
			ts.insert(t);
	std::vector<Quad> out;
	Quad rest = q;
	double done = 0.0;
	for (double t : ts)
	{
		const auto parts = split_quad(rest, (t - done) / (1 - done));
		out.push_back(parts.first);
		rest = parts.second;
		done = t;
	}
	out.push_back(rest);
	return out;
}

Point clamp(const Point& p, const Point& lo, const Point& hi)
{
	return { std::min(std::max(p[0], lo[0]), hi[0]), std::min(std::max(p[1], lo[1]), hi[1]) };
}

bool border_line(const Point& p0, const Point& p1, const Point& lo, const Point& hi, Line& line)
{
	for (int axis = 0; axis < 2; ++axis)
		for (double value : { lo[axis], hi[axis] })
			if (std::abs(p0[axis] - value) < 1e-12 && std::abs(p1[axis] - value) < 1e-12)
			{
				line = { axis, value };
				return true;
			}
	return false;
}

std::pair<QContour, int> clip_contour(const QContour& contour, const Point& lo, const Point& hi)
{
	const std::vector<Line> lines{ { 0, lo[0] }, { 0, hi[0] }, { 1, lo[1] }, { 1, hi[1] } };
	struct Item
	{
		bool curve;
		Quad q;
		Point a, b;
	};
	std::vector<Item> out;
	int inside = 0;
	for (const auto& q : contour)
		for (const auto& s : pieces_of(q, lines))
		{
			const Point mid = bezier(s, 0.5);
			if (mid[0] >= lo[0] - 1e-12 && mid[1] >= lo[1] - 1e-12 && mid[0] <= hi[0] + 1e-12 && mid[1] <= hi[1] + 1e-12)
			{
				out.push_back({ true, s, {}, {} });
				++inside;
			}
			else
			{
				const Point a = clamp(s[0], lo, hi);
				const Point b = clamp(s[2], lo, hi);
				if (norm(sub(b, a)) > 1e-12)
					out.push_back({ false, {}, a, b });
			}
		}
	std::vector<Item> merged;
	for (const auto& item : out)
	{
		if (!item.curve && !merged.empty() && !merged.back().curve)
		{
			const Point a0 = merged.back().a;
			const Point b0 = merged.back().b;
			Line l0{};
			Line l1{};
			Line l2{};
			if (border_line(a0, b0, lo, hi, l0) && border_line(b0, item.b, lo, hi, l1) && border_line(item.a, item.b, lo, hi, l2) &&
				l0.axis == l1.axis && l0.value == l1.value && l0.axis == l2.axis && l0.value == l2.value)
			{
				merged.back().b = item.b;
				continue;
			}
		}
		merged.push_back(item);
	}
	QContour curves;
	for (const auto& item : merged)
	{
		if (item.curve)
			curves.push_back(item.q);
		else if (norm(sub(item.b, item.a)) > 1e-12)
			curves.push_back({ item.a, div(add(item.a, item.b), 2), item.b });
	}
	return { curves, inside };
}

double area(const QContour& curves)
{
	std::vector<Point> pts;
	for (const auto& q : curves)
		for (int j = 0; j < 8; ++j)
			pts.push_back(bezier(q, j * (1.0 / 8)));
	double sum = 0;
	for (size_t i = 0; i < pts.size(); ++i)
	{
		const Point& a = pts[i];
		const Point& b = pts[(i + 1) % pts.size()];
		sum += a[0] * b[1] - b[0] * a[1];
	}
	return 0.5 * sum;
}

std::vector<std::vector<QContour>> split_shape(const std::vector<QContour>& contours, double radius)
{
	double x0 = contours[0][0][0][0];
	double x1 = x0;
	double y0 = contours[0][0][0][1];
	double y1 = y0;
	for (const auto& c : contours)
		for (const auto& q : c)
			for (const auto& p : q)
			{
				x0 = std::min(x0, p[0]);
				x1 = std::max(x1, p[0]);
				y0 = std::min(y0, p[1]);
				y1 = std::max(y1, p[1]);
			}
	const double size = 2 * radius / RETICLE_GRID;
	auto cell = [&](double v)
	{
		return std::min(std::max(int(std::floor((v + radius) / size)), 0), RETICLE_GRID - 1);
	};
	double whole = 0;
	for (const auto& c : contours)
		whole += area(c);
	whole = std::abs(whole);
	std::vector<std::vector<QContour>> pieces;
	for (int cy = cell(y0); cy <= cell(y1); ++cy)
		for (int cx = cell(x0); cx <= cell(x1); ++cx)
		{
			const Point lo{ cx * size - radius, cy * size - radius };
			const Point hi{ lo[0] + size, lo[1] + size };
			std::vector<QContour> piece;
			double total = 0;
			for (const auto& c : contours)
			{
				auto [curves, n] = clip_contour(c, lo, hi);
				if (!curves.empty() && (n || std::abs(area(curves)) > 1e-12))
				{
					total += area(curves);
					piece.push_back(curves);
				}
			}
			if (!piece.empty() && std::abs(total) > 1e-9 * std::max(whole, 1e-12))
				pieces.push_back(piece);
		}
	return pieces;
}

// --- the atlas (reticle_layout.h, every byte in gamedata/shaders/r3/reticle_vector.h) ------------------------

struct Piece
{
	int role, mark;
	bool sfp, dial;
	std::array<int, 3> colour;
	int group;
	std::vector<QContour> contours;
	double opacity;
	int replaced_marks;
};

void push16(std::vector<std::uint8_t>& b, int v)
{
	b.push_back(std::uint8_t(v & 255));
	b.push_back(std::uint8_t((v >> 8) & 255));
}

int checked(long long v, long long lo, long long hi, const char* what)
{
	if (v < lo || v > hi)
		throw Error(std::string(what) + " out of range");
	return int(v);
}

struct MaskImage
{
	std::vector<std::uint8_t> pixels;
	int width = 0;
	int height = 0;
};

// The settings record (reticle_layout.h). `half` is the viewBox half-width: lengths become half-squares.
std::vector<std::uint8_t> settings_record(const Settings& s, double radius, double half, int marks)
{
	auto u8 = [](double v, double scale)
	{
		return std::uint8_t(checked(round_even(v * scale), 0, 255, "u8 setting"));
	};
	auto u16 = [](double v, double scale)
	{
		return checked(round_even(v * scale), 0, 65535, "u16 setting");
	};
	auto length = [half](double v, double lo, double hi, const char* key)
	{
		if (!(v / half >= lo && v / half <= hi))
			throw Error(std::string(key) + " " + number_text(v) + " is outside " + number_text(lo * half) + " to " +
				number_text(hi * half) + " (SVG units)");
		return v / half;
	};
	std::vector<std::uint8_t> r;
	push16(r, u16(radius, 32767));
	r.push_back(std::uint8_t(marks));
	r.push_back(s.drawing_colours ? 1 : 0);
	push16(r, u16(s.luminance, 512));
	r.push_back(u8(s.glow_strength, 32));
	r.push_back(u8(s.glow_size, 32));
	r.push_back(u8(s.fibre, 32));
	r.push_back(u8(s.fibre_glow_strength, 32));
	r.push_back(u8(s.fibre_glow_size, 32));
	r.push_back(std::uint8_t(s.steps.size()));
	for (size_t i = 0; i < 8; ++i)
		r.push_back(i < s.steps.size() ? u8(s.steps[i], 255) : 0);
	const Hologram& h = s.hologram;
	const Mask& m = s.mask;
	r.push_back(u8(h.softness, 32));
	r.push_back(u8(h.level, 100));
	r.push_back(u8(h.ghost_level, 255));
	r.push_back(m.present ? u8(m.depth, 255) : 0);
	push16(r, int(round_even(length(h.ghost_x, -1, 1, "ghost_offset") * 32767)) & 0xFFFF);
	push16(r, int(round_even(length(h.ghost_y, -1, 1, "ghost_offset") * 32767)) & 0xFFFF);
	push16(r, m.present ? u16(length(m.size, 1.0 / 4096, 15.99, "mask size"), 4096) : 0);
	push16(r, m.present ? u16(length(m.eye_shift, 0, 1, "mask eye_shift"), 65535) : 0);
	r.push_back(m.present ? u8(m.animate, 16) : 0);
	if (r.size() != RETICLE_RECORD_GRAIN_RATE + 1)
		throw std::logic_error("settings record out of step with reticle_layout.h");
	r.resize(RETICLE_RECORD_BYTES, 0);
	return r;
}

int code(double v, double scale)
{
	return std::max(-32767, std::min(32767, int(round_even(v / scale))));
}

int log2i(unsigned v)
{
	int n = 0;
	while ((1u << n) < v)
		++n;
	return n;
}

int byte_sum(const std::vector<std::uint8_t>& bytes)
{
	int sum = 0;
	for (auto b : bytes)
		sum += b;
	return sum;
}

Texture encode_atlas(
	const std::vector<Piece>& pieces, const std::vector<std::uint8_t>& record, double radius, int flags, const MaskImage* mask_image)
{
	if (pieces.empty() || (int)pieces.size() > MAX_PIECES)
		throw Error(std::to_string(pieces.size()) + " pieces; a vector reticle holds 1 to " + std::to_string(MAX_PIECES));
	const double scale = radius / 32767;

	// the pieces: role, flags (bit 0 sfp, bit 1 dial, bits 4-7 mark), r, g, b, 0, u16 group, u16 first curve, u16 curve count,
	// s16 bounds min x, min y, max x, max y
	std::vector<std::uint8_t> descriptors;
	std::vector<std::array<int, 2>> points;
	std::vector<std::array<int, 4>> bounds;
	for (const auto& s : pieces)
	{
		const size_t first = points.size() / 3;
		for (const auto& contour : s.contours)
		{
			const size_t start = points.size();
			for (const auto& q : contour)
			{
				std::array<std::array<int, 2>, 3> c;
				for (int k = 0; k < 3; ++k)
					c[k] = { code(q[k][0], scale), code(q[k][1], scale) };
				if (points.size() > start)
					c[0] = points.back();
				points.insert(points.end(), c.begin(), c.end());
			}
			points.back() = points[start];
		}
		int x0 = 32767;
		int y0 = 32767;
		int x1 = -32767;
		int y1 = -32767;
		for (size_t i = first * 3; i < points.size(); ++i)
		{
			x0 = std::min(x0, points[i][0]);
			y0 = std::min(y0, points[i][1]);
			x1 = std::max(x1, points[i][0]);
			y1 = std::max(y1, points[i][1]);
		}
		bounds.push_back({ x0, y0, x1, y1 });
		descriptors.push_back(std::uint8_t(s.role));
		descriptors.push_back(std::uint8_t((s.sfp ? 1 : 0) | (s.dial ? 2 : 0) | (s.mark << 4)));
		for (int c : s.colour)
			descriptors.push_back(std::uint8_t(c));
		descriptors.push_back(std::uint8_t(round_even(s.opacity * 255)));
		push16(descriptors, s.group);
		push16(descriptors, int(first));
		push16(descriptors, int(points.size() / 3 - first));
		for (int v : { x0, y0, x1, y1 })
			push16(descriptors, v & 0xFFFF);
		push16(descriptors, s.replaced_marks);
		push16(descriptors, 0);
	}
	const size_t curves = points.size() / 3;
	if (curves > 65535)
		throw Error(std::to_string(curves) + " curves; a vector reticle holds at most 65535");

	// the shape grid: per cell, the pieces whose bounds come within one cell of it, each with its mark
	const double cell_size = 2 * 32767.0 / RETICLE_GRID;
	std::vector<std::vector<int>> members(RETICLE_GRID * RETICLE_GRID);
	for (size_t i = 0; i < bounds.size(); ++i)
	{
		const auto& b = bounds[i];
		const int fx = std::max(0, int(std::floor((b[0] + 32767) / cell_size)) - 1);
		const int fy = std::max(0, int(std::floor((b[1] + 32767) / cell_size)) - 1);
		const int lx = std::min(RETICLE_GRID - 1, int(std::floor((b[2] + 32767) / cell_size)) + 1);
		const int ly = std::min(RETICLE_GRID - 1, int(std::floor((b[3] + 32767) / cell_size)) + 1);
		for (int y = fy; y <= ly; ++y)
			for (int x = fx; x <= lx; ++x)
				members[y * RETICLE_GRID + x].push_back(int(i));
	}
	std::vector<std::uint8_t> cells, lists;
	for (const auto& listed : members)
	{
		push16(cells, int(lists.size() / 2));
		push16(cells, int(listed.size()));
		for (int i : listed)
			push16(lists, i | (pieces[i].mark << 12));
	}
	const size_t entries = lists.size() / 2;
	if (entries > 65535)
		throw Error("grid lists of " + std::to_string(entries) + " entries; a vector reticle holds at most 65535");

	std::vector<std::uint8_t> stream = record;
	stream.insert(stream.end(), descriptors.begin(), descriptors.end());
	for (const auto& p : points)
	{
		push16(stream, p[0] & 0xFFFF);
		push16(stream, p[1] & 0xFFFF);
	}
	stream.insert(stream.end(), cells.begin(), cells.end());
	stream.insert(stream.end(), lists.begin(), lists.end());
	stream.resize((stream.size() + 3) / 4 * 4, 0);

	const int rows = int((stream.size() / 4 + RETICLE_STREAM_WIDTH - 1) / RETICLE_STREAM_WIDTH);
	const int mask_w = mask_image ? mask_image->width : 0;
	const int mask_h = mask_image ? mask_image->height : 0;
	const int width = std::max(RETICLE_STREAM_WIDTH, mask_w);
	const int mask_row = 1 + rows;
	const int height = 1 << std::max(4, log2i(unsigned(mask_row + mask_h)));

	Texture t;
	t.width = width;
	t.height = height;
	t.rgba.assign(size_t(width) * height * 4, 0);
	for (size_t i = 0; i < stream.size() / 4; ++i)
		std::memcpy(&t.rgba[((1 + i / RETICLE_STREAM_WIDTH) * width + i % RETICLE_STREAM_WIDTH) * 4], &stream[i * 4], 4);
	int mean = 0;
	if (mask_image)
	{
		double sum = 0;
		for (int y = 0; y < mask_h; ++y)
			for (int x = 0; x < mask_w; ++x)
			{
				std::uint8_t* texel = &t.rgba[((size_t(mask_row) + y) * width + x) * 4];
				texel[0] = mask_image->pixels[size_t(y) * mask_w + x];
				texel[3] = 255;
				sum += texel[0];
			}
		mean = int(std::max<long long>(1, round_even(sum / (double(mask_w) * mask_h))));
	}
	const int count = int(pieces.size());
	std::vector<std::uint8_t> head{ 'R', 'E', 'T', 'I', 'C', 'L', 'E', std::uint8_t(RETICLE_FORMAT_VERSION), std::uint8_t(log2i(width)),
		std::uint8_t(log2i(height)), std::uint8_t(flags), 0 };
	push16(head, count);
	push16(head, int(curves));
	push16(head, int(entries));
	head.push_back(std::uint8_t(mask_w ? log2i(mask_w) : 0));
	head.push_back(std::uint8_t(mask_h ? log2i(mask_h) : 0));
	push16(head, mask_row);
	head.push_back(std::uint8_t(mean));
	head.push_back(0);
	const int header_sum = byte_sum(head);
	const int record_sum = byte_sum(record);
	push16(head, record_sum & 0xFFFF);
	push16(head, header_sum & 0xFFFF);
	std::memcpy(t.rgba.data(), head.data(), head.size());
	return t;
}

// The mask as grey bytes from an uncompressed .dds (its top mip level): 8, 24 or 32 bits per pixel with channel
// masks, or a DX10 header with R8, R8G8B8A8 or B8G8R8A8. Colour becomes ITU-R 601-2 luma, fixed point.
MaskImage decode_mask(const std::vector<std::uint8_t>& file)
{
	auto u32 = [&](size_t at)
	{
		return std::uint32_t(file[at]) | std::uint32_t(file[at + 1]) << 8 | std::uint32_t(file[at + 2]) << 16 | std::uint32_t(file[at + 3]) << 24;
	};
	if (file.size() < 128 || u32(0) != 0x20534444u || u32(4) != 124)
		throw Error("mask image: not a .dds file");
	const int w = int(u32(16)), h = int(u32(12));
	if (w < 2 || h < 2 || w > 1024 || h > 1024 || (w & (w - 1)) || (h & (h - 1)))
		throw Error("mask image: a power of two from 2 to 1024 in each direction, not " + std::to_string(w) + " x " + std::to_string(h));
	std::uint32_t bits = u32(88), masks[3] = { u32(92), u32(96), u32(100) };
	size_t data = 128;
	if (u32(80) & 0x4u) // a FourCC: only the DX10 header with an uncompressed 8-bit format
	{
		const std::uint32_t format = u32(84) == 0x30315844u && file.size() >= 148 ? u32(128) : 0;
		if (format == 61) // DXGI_FORMAT_R8_UNORM
			bits = 8, masks[0] = masks[1] = masks[2] = 0xFF;
		else if (format == 28 || format == 87) // R8G8B8A8_UNORM, B8G8R8A8_UNORM
			bits = 32, masks[0] = format == 28 ? 0xFFu : 0xFF0000u, masks[1] = 0xFF00u, masks[2] = format == 28 ? 0xFF0000u : 0xFFu;
		else if (format == 29 || format == 91) // the _SRGB twins: grain is an amount, black to white, not a colour
			throw Error("mask image: tagged sRGB; save it linear (UNORM), e.g. L8 or R8");
		else
			throw Error("mask image: unsupported format; save it as an uncompressed .dds (L8/R8, RGB8 or RGBA8)");
		data = 148;
	}
	if ((bits != 8 && bits != 24 && bits != 32) || !masks[0])
		throw Error("mask image: 8, 24 or 32 bits per pixel, uncompressed");
	if (bits == 8 || !masks[1] || !masks[2]) // luminance: the red mask is the grey
		masks[1] = masks[2] = masks[0];
	for (std::uint32_t mask : masks)
		if (mask / (mask & (~mask + 1)) != 0xFF) // the mask's lowest bit divides it down to the channel
			throw Error("mask image: 8 bits per channel");
	const size_t bytes = bits / 8;
	if (file.size() < data + size_t(w) * h * bytes)
		throw Error("mask image: the file is shorter than its pixels");
	auto channel = [](std::uint32_t v, std::uint32_t mask) { return (v & mask) / (mask & (~mask + 1)); };
	MaskImage m;
	m.width = w;
	m.height = h;
	m.pixels.resize(size_t(w) * h);
	for (size_t i = 0; i < m.pixels.size(); ++i)
	{
		std::uint32_t v = 0;
		for (size_t b = 0; b < bytes; ++b)
			v |= std::uint32_t(file[data + i * bytes + b]) << (8 * b);
		const unsigned r = channel(v, masks[0]), g = channel(v, masks[1]), b = channel(v, masks[2]);
		m.pixels[i] = std::uint8_t((r * 19595 + g * 38470 + b * 7471 + 0x8000) >> 16); // weights sum to 65536: grey stays exact
	}
	return m;
}
}

bool Build(const std::string& texture_name, const std::string& svg_text, const std::string& settings_text, const ReadFile& read,
	Texture& out, Report& report)
{
	try
	{
		const Settings s = parse_settings(settings_text);
		SvgReticle svg = ReadSvg(svg_text);
		if (!svg.errors.empty())
		{
			report.errors.insert(report.errors.end(), svg.errors.begin(), svg.errors.end());
			return false;
		}
		const std::vector<Shape> shapes = reticle_shapes(svg, s);

		struct Drawn
		{
			const Shape* shape;
			std::vector<QContour> contours;
		};
		std::vector<Drawn> drawn;
		for (const auto& sh : shapes)
		{
			std::vector<QContour> quads;
			for (const auto& c : sh.contours)
				quads.push_back(quads_of(c));
			int dropped = 0;
			auto contours = oriented(quads, dropped);
			if (dropped)
				report.warnings.push_back(sh.source + ": " + std::to_string(dropped) + " of its " + std::to_string(quads.size()) +
					" contours lie inside its other contours or have no area, and draw nothing");
			if (!contours.empty())
				drawn.push_back({ &sh, contours });
		}
		if (drawn.empty())
			throw Error("no filled shapes to draw");

		double reach = 0;
		int marks = 1;
		int flags = s.holo ? RETICLE_FLAG_HOLO : 0;
		for (const auto& d : drawn)
		{
			for (const auto& c : d.contours)
				for (const auto& q : c)
					for (const auto& p : q)
						reach = std::max({ reach, std::abs(p[0]), std::abs(p[1]) });
			marks = std::max(marks, d.shape->mark);
			flags |= d.shape->dial ? RETICLE_FLAG_DIAL_PARTS : (d.shape->sfp ? RETICLE_FLAG_SFP_PARTS : RETICLE_FLAG_FFP_PARTS);
			if (d.shape->role == RETICLE_ROLE_ILLUM || d.shape->role == RETICLE_ROLE_FIBRE)
				flags |= RETICLE_FLAG_ILLUMINATES;
			if (d.shape->role == RETICLE_ROLE_FIBRE)
				flags |= RETICLE_FLAG_FIBRE;
			if (d.shape->role == RETICLE_ROLE_COLOUR)
				flags |= RETICLE_FLAG_PAINT;
		}
		if (reach > 1)
			throw Error("shapes reach outside the SVG page (after scale and offset), where they cannot be drawn");
		const double radius = (std::floor(reach * 32767) + 1) / 32767; // the grid's half-width, just past the drawing
		const auto record = settings_record(s, radius, svg.view_box[2] / 2 / s.scale, marks);

		std::vector<Piece> pieces;
		for (size_t i = 0; i < drawn.size(); ++i)
		{
			const Shape& sh = *drawn[i].shape;
			for (auto& contours : split_shape(drawn[i].contours, radius))
				pieces.push_back({ sh.role, sh.mark, sh.sfp, sh.dial, sh.colour, int(i), contours, sh.opacity, sh.replaced_marks });
		}

		MaskImage mask_image;
		if (s.mask.present)
		{
			const auto file = read ? read(s.mask.image) : std::vector<std::uint8_t>();
			if (file.empty())
				throw Error("mask image '" + s.mask.image + "' not found next to the settings");
			mask_image = decode_mask(file);
		}
		out = encode_atlas(pieces, record, radius, flags, s.mask.present ? &mask_image : nullptr);
		report.notes.push_back(std::to_string(drawn.size()) + " shapes in " + std::to_string(pieces.size()) + " pieces, " +
			std::to_string(out.width) + " x " + std::to_string(out.height) + " RGBA8" +
			((flags & RETICLE_FLAG_SFP_PARTS) ? ((flags & RETICLE_FLAG_FFP_PARTS) ? ", dual focal plane" : ", second focal plane") : "") +
			((flags & RETICLE_FLAG_DIAL_PARTS) ? ", turning dial" : ""));
		return true;
	}
	catch (const std::exception& e)
	{
		report.errors.push_back(texture_name.empty() ? e.what() : texture_name + ": " + e.what());
		return false;
	}
}

std::vector<std::uint8_t> DdsFile(const Texture& t)
{
	std::vector<std::uint8_t> f{ 'D', 'D', 'S', ' ' };
	auto put32 = [&](std::uint32_t v)
	{
		for (int i = 0; i < 4; ++i)
			f.push_back(std::uint8_t(v >> (8 * i)));
	};
	for (std::uint32_t v : { 124u, 0x1u | 0x2u | 0x4u | 0x1000u | 0x8u, t.height, t.width, t.width * 4, 0u, 1u })
		put32(v);
	f.insert(f.end(), 44, 0);
	for (std::uint32_t v : { 32u, 0x41u, 0u, 32u, 0xFFu, 0xFF00u, 0xFF0000u, 0xFF000000u, 0x1000u, 0u, 0u, 0u, 0u })
		put32(v);
	f.insert(f.end(), t.rgba.begin(), t.rgba.end());
	return f;
}
}
