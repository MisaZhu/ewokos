#ifndef WIDGET_MARKDOWN_MATH_HH
#define WIDGET_MARKDOWN_MATH_HH

#include <graph/graph.h>
#include <font/font.h>
#include <memory>
#include <string>
#include <vector>

namespace Ewok {
namespace MarkdownMath {

struct Box;
typedef std::shared_ptr<Box> BoxPtr;

/* A laid-out TeX math box.  Coordinates: width >= 0, ascent above the
 * baseline, descent below the baseline (both >= 0, y grows downward when
 * drawing).  childX/childY hold each child's offset relative to this box's
 * origin/baseline. */
struct Box {
	enum Kind { Glyph, Row, Frac, Sqrt, Scripts, Limits, Delim, Matrix, Accent, Rule, Space };
	Kind kind;
	int width;
	int ascent;
	int descent;
	int fontSize;
	bool italic;
	bool bold;
	int padL;       /* left bearing inside a Glyph box */
	int thickness;  /* rule/bar thickness */
	int gap;        /* generic gap (fraction padding, matrix right delim width, ...) */
	int align;      /* frac bar offset / accent type / matrix left delim width */
	int role;       /* 0 normal, 1 limits-above-below operator, 2 integral */
	std::string text;   /* glyph text, operator name, matrix env */
	std::string text2;  /* right delimiter for Delim */
	std::vector<BoxPtr> children;
	std::vector<int> childX;
	std::vector<int> childY;

	Box(Kind k = Row)
		: kind(k), width(0), ascent(0), descent(0), fontSize(0), italic(false),
		  bold(false), padL(0), thickness(1), gap(0), align(0), role(0) {}
	int height() const { return ascent + descent; }
};

struct Metrics {
	int ascent;
	int descent;
	int height;
};

/* Cached face metrics for font at size. */
Metrics fontMetrics(font_t* font, int size);

/* Parse a TeX math source into a laid-out box tree. */
BoxPtr parse(const std::string& tex, int fontSize, bool display, font_t* font);

/* Draw the box with its baseline origin at (x, baselineY). */
void draw(graph_t* g, const Box* box, int x, int baselineY, uint32_t color, font_t* font);

/* UTF-8 helpers shared with the Markdown widget. */
int utf8Decode(const char* s, uint32_t& cp);
std::string utf8Encode(uint32_t cp);

}
}

#endif
