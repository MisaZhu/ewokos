/* MarkdownMath.cc -- compact TeX math typesetter for the Markdown widget.
 *
 * Recursive-descent parser producing a box tree (width/ascent/descent) that
 * is drawn with graph_* primitives and the FreeType glyph cache.  Supported:
 *   - symbols, Greek letters, operators, arrows, relation/binary spacing
 *   - superscripts/subscripts, primes
 *   - fractions (\frac, \dfrac, \tfrac), \binom
 *   - roots (\sqrt{x}, \sqrt[n]{x})
 *   - auto-sized delimiters (\left( ... \right))
 *   - big operators with limits (\sum_{i=1}^{n}, \prod, \lim, \int_0^1)
 *   - matrices (matrix/pmatrix/bmatrix/Bmatrix/vmatrix, & and \\)
 *   - accents (\vec, \bar, \overline, \underline, \hat, \tilde, \dot, \ddot)
 *   - text and font-style switches (\text, \mathrm, \mathbf, \mathit, \mathbb)
 *   - spacing commands (\, \; \: \! \quad \qquad)
 */
#include "MarkdownMath.h"
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <map>
#include <algorithm>

using namespace std;

namespace Ewok {
namespace MarkdownMath {

/* ------------------------------------------------------------------ */
/* UTF-8 helpers                                                       */
/* ------------------------------------------------------------------ */
int utf8Decode(const char* s, uint32_t& cp) {
	const unsigned char* p = (const unsigned char*)s;
	if(p == NULL || p[0] == 0) {
		cp = 0;
		return 0;
	}
	unsigned char c = p[0];
	if(c < 0x80) {
		cp = c;
		return 1;
	}
	int len = 1;
	if((c & 0xE0) == 0xC0) { cp = c & 0x1F; len = 2; }
	else if((c & 0xF0) == 0xE0) { cp = c & 0x0F; len = 3; }
	else if((c & 0xF8) == 0xF0) { cp = c & 0x07; len = 4; }
	else { cp = 0xFFFD; return 1; }
	for(int i = 1; i < len; i++) {
		unsigned char n = p[i];
		if((n & 0xC0) != 0x80) {
			cp = 0xFFFD;
			return i;
		}
		cp = (cp << 6) | (n & 0x3F);
	}
	return len;
}

std::string utf8Encode(uint32_t cp) {
	char buf[8];
	int n = 0;
	if(cp < 0x80) {
		buf[n++] = (char)cp;
	}
	else if(cp < 0x800) {
		buf[n++] = (char)(0xC0 | (cp >> 6));
		buf[n++] = (char)(0x80 | (cp & 0x3F));
	}
	else if(cp < 0x10000) {
		buf[n++] = (char)(0xE0 | (cp >> 12));
		buf[n++] = (char)(0x80 | ((cp >> 6) & 0x3F));
		buf[n++] = (char)(0x80 | (cp & 0x3F));
	}
	else {
		buf[n++] = (char)(0xF0 | (cp >> 18));
		buf[n++] = (char)(0x80 | ((cp >> 12) & 0x3F));
		buf[n++] = (char)(0x80 | ((cp >> 6) & 0x3F));
		buf[n++] = (char)(0x80 | (cp & 0x3F));
	}
	return std::string(buf, (size_t)n);
}

/* ------------------------------------------------------------------ */
/* Font metrics                                                        */
/* ------------------------------------------------------------------ */
Metrics fontMetrics(font_t* font, int size) {
	static std::map<int, Metrics> cache;
	if(size < 1)
		size = 1;
	std::map<int, Metrics>::iterator it = cache.find(size);
	if(it != cache.end())
		return it->second;
	Metrics m;
	face_info_t f;
	if(font != NULL && font_get_face(font, (uint32_t)size, &f) == 0 && f.height > 0) {
		m.ascent = f.ascender / 64;
		m.height = (int)(f.height / 64);
		if(m.ascent <= 0)
			m.ascent = (size * 4) / 5;
		if(m.height <= m.ascent)
			m.height = m.ascent + size / 4;
		m.descent = m.height - m.ascent;
	}
	else {
		m.ascent = (size * 4) / 5;
		m.descent = size / 4;
		m.height = m.ascent + m.descent;
	}
	cache[size] = m;
	return m;
}

/* ------------------------------------------------------------------ */
/* Box constructors                                                    */
/* ------------------------------------------------------------------ */
static BoxPtr glyphBox(const std::string& text, int size, bool italic, bool bold, font_t* font) {
	BoxPtr b = make_shared<Box>(Box::Glyph);
	b->text = text;
	b->fontSize = size;
	b->italic = italic;
	b->bold = bold;
	Metrics m = fontMetrics(font, size);
	b->ascent = m.ascent;
	b->descent = m.descent;
	int w = 0;
	const char* p = text.c_str();
	while(*p != 0) {
		uint32_t cp = 0;
		int len = utf8Decode(p, cp);
		if(len <= 0)
			break;
		uint32_t cw = 0;
		font_char_size(cp, font, (uint32_t)size, &cw, NULL);
		w += (int)cw;
		p += len;
	}
	b->width = w;
	return b;
}

static BoxPtr spaceBox(int width) {
	BoxPtr b = make_shared<Box>(Box::Space);
	if(width < 0)
		width = 0;
	b->width = width;
	b->ascent = 0;
	b->descent = 0;
	return b;
}

static BoxPtr padded(BoxPtr b, int left, int right) {
	if(b == NULL)
		return b;
	if(b->kind == Box::Glyph) {
		b->padL += left;
		b->width += left + right;
		return b;
	}
	BoxPtr row = make_shared<Box>(Box::Row);
	row->fontSize = b->fontSize;
	row->children.push_back(spaceBox(left));
	row->children.push_back(b);
	row->children.push_back(spaceBox(right));
	row->childX.push_back(0);
	row->childX.push_back(left);
	row->childX.push_back(left + b->width);
	row->childY.push_back(0);
	row->childY.push_back(0);
	row->childY.push_back(0);
	row->width = left + b->width + right;
	row->ascent = b->ascent;
	row->descent = b->descent;
	return row;
}

static void appendChild(BoxPtr row, BoxPtr child) {
	if(child == NULL)
		return;
	row->children.push_back(child);
}

static void finishRow(BoxPtr row, int size) {
	row->kind = Box::Row;
	row->fontSize = size;
	int x = 0;
	int asc = 0, desc = 0;
	row->childX.resize(row->children.size());
	row->childY.resize(row->children.size());
	for(size_t i = 0; i < row->children.size(); i++) {
		BoxPtr c = row->children[i];
		row->childX[i] = x;
		row->childY[i] = 0;
		x += c->width;
		if(c->ascent > asc) asc = c->ascent;
		if(c->descent > desc) desc = c->descent;
	}
	row->width = x;
	row->ascent = asc;
	row->descent = desc;
}

/* ------------------------------------------------------------------ */
/* Delimiters                                                          */
/* ------------------------------------------------------------------ */
static int delimWidth(const std::string& d, int height, int fontSize, font_t* font) {
	if(d.empty())
		return 0;
	if(d == "|" || d == "\xE2\x80\x96") { /* | or ‖ */
		int t = std::max(1, fontSize / 12);
		return (d.size() > 1 ? t * 4 : t) + std::max(2, fontSize / 8);
	}
	uint32_t cp = 0;
	utf8Decode(d.c_str(), cp);
	int fs = std::max(fontSize, (int)(height * 1.05f));
	uint32_t w = 0, h = 0;
	font_char_size(cp, font, (uint32_t)fs, &w, &h);
	if(w == 0)
		w = (uint32_t)fs / 3;
	return (int)w + std::max(2, fontSize / 8);
}

static void drawDelimiter(graph_t* g, const std::string& d, int x, int centerY,
		int height, int fontSize, uint32_t color, font_t* font) {
	if(d.empty())
		return;
	int pad = std::max(2, fontSize / 8);
	if(d == "|" || d == "\xE2\x80\x96") {
		int t = std::max(1, fontSize / 12);
		int hh = std::max(height, fontSize);
		graph_fill_rect(g, x + t / 2 + 1, centerY - hh / 2, t, hh, color);
		if(d.size() > 1)
			graph_fill_rect(g, x + t / 2 + 1 + t * 2, centerY - hh / 2, t, hh, color);
		return;
	}
	uint32_t cp = 0;
	utf8Decode(d.c_str(), cp);
	int fs = std::max(fontSize, (int)(height * 1.05f));
	Metrics m = fontMetrics(font, fs);
	graph_draw_unicode_font_ex(g, x + pad / 2, centerY - m.ascent / 2, cp,
			font, (uint32_t)fs, color, 0, 0, NULL, NULL);
}

/* ------------------------------------------------------------------ */
/* Symbol table                                                        */
/* ------------------------------------------------------------------ */
struct SymDef {
	const char* cmd;
	uint32_t cp;
	uint8_t cls;      /* 0 ord, 1 bin, 2 rel, 3 open, 4 close, 5 punct, 6 lim-op, 7 integral */
	uint8_t italic;
};

static const SymDef symTable[] = {
	/* Greek lowercase */
	{"alpha", 0x03B1, 0, 1}, {"beta", 0x03B2, 0, 1}, {"gamma", 0x03B3, 0, 1},
	{"delta", 0x03B4, 0, 1}, {"epsilon", 0x03B5, 0, 1}, {"varepsilon", 0x03B5, 0, 1},
	{"zeta", 0x03B6, 0, 1}, {"eta", 0x03B7, 0, 1}, {"theta", 0x03B8, 0, 1},
	{"vartheta", 0x03D1, 0, 1}, {"iota", 0x03B9, 0, 1}, {"kappa", 0x03BA, 0, 1},
	{"lambda", 0x03BB, 0, 1}, {"mu", 0x03BC, 0, 1}, {"nu", 0x03BD, 0, 1},
	{"xi", 0x03BE, 0, 1}, {"pi", 0x03C0, 0, 1}, {"varpi", 0x03D6, 0, 1},
	{"rho", 0x03C1, 0, 1}, {"varrho", 0x03F1, 0, 1}, {"sigma", 0x03C3, 0, 1},
	{"varsigma", 0x03C2, 0, 1}, {"tau", 0x03C4, 0, 1}, {"upsilon", 0x03C5, 0, 1},
	{"phi", 0x03C6, 0, 1}, {"varphi", 0x03D5, 0, 1}, {"chi", 0x03C7, 0, 1},
	{"psi", 0x03C8, 0, 1}, {"omega", 0x03C9, 0, 1}, {"ell", 0x2113, 0, 1},
	{"hbar", 0x210F, 0, 0},
	/* Greek uppercase */
	{"Gamma", 0x0393, 0, 0}, {"Delta", 0x0394, 0, 0}, {"Theta", 0x0398, 0, 0},
	{"Lambda", 0x039B, 0, 0}, {"Xi", 0x039E, 0, 0}, {"Pi", 0x03A0, 0, 0},
	{"Sigma", 0x03A3, 0, 0}, {"Upsilon", 0x03A5, 0, 0}, {"Phi", 0x03A6, 0, 0},
	{"Psi", 0x03A8, 0, 0}, {"Omega", 0x03A9, 0, 0},
	/* Binary operators */
	{"pm", 0x00B1, 1, 0}, {"mp", 0x2213, 1, 0}, {"times", 0x00D7, 1, 0},
	{"div", 0x00F7, 1, 0}, {"cdot", 0x22C5, 1, 0}, {"ast", 0x2217, 1, 0},
	{"star", 0x22C6, 1, 0}, {"circ", 0x2218, 1, 0}, {"bullet", 0x2219, 1, 0},
	{"oplus", 0x2295, 1, 0}, {"otimes", 0x2297, 1, 0}, {"cup", 0x222A, 1, 0},
	{"cap", 0x2229, 1, 0}, {"wedge", 0x2227, 1, 0}, {"vee", 0x2228, 1, 0},
	{"land", 0x2227, 1, 0}, {"lor", 0x2228, 1, 0}, {"setminus", 0x2216, 1, 0},
	/* Relations */
	{"le", 0x2264, 2, 0}, {"leq", 0x2264, 2, 0}, {"ge", 0x2265, 2, 0},
	{"geq", 0x2265, 2, 0}, {"ne", 0x2260, 2, 0}, {"neq", 0x2260, 2, 0},
	{"approx", 0x2248, 2, 0}, {"equiv", 0x2261, 2, 0}, {"sim", 0x223C, 2, 0},
	{"simeq", 0x2243, 2, 0}, {"cong", 0x2245, 2, 0}, {"propto", 0x221D, 2, 0},
	{"ll", 0x226A, 2, 0}, {"gg", 0x226B, 2, 0}, {"in", 0x2208, 2, 0},
	{"notin", 0x2209, 2, 0}, {"subset", 0x2282, 2, 0}, {"subseteq", 0x2286, 2, 0},
	{"supset", 0x2283, 2, 0}, {"supseteq", 0x2287, 2, 0},
	{"to", 0x2192, 2, 0}, {"rightarrow", 0x2192, 2, 0}, {"leftarrow", 0x2190, 2, 0},
	{"gets", 0x2190, 2, 0}, {"leftrightarrow", 0x2194, 2, 0},
	{"Rightarrow", 0x21D2, 2, 0}, {"Leftarrow", 0x21D0, 2, 0},
	{"Leftrightarrow", 0x21D4, 2, 0}, {"mapsto", 0x21A6, 2, 0},
	{"implies", 0x27F9, 2, 0}, {"iff", 0x27FA, 2, 0}, {"mid", 0x2223, 2, 0},
	{"parallel", 0x2225, 2, 0}, {"perp", 0x22A5, 2, 0},
	/* Ordinary symbols */
	{"infty", 0x221E, 0, 0}, {"partial", 0x2202, 0, 1}, {"nabla", 0x2207, 0, 0},
	{"forall", 0x2200, 0, 0}, {"exists", 0x2203, 0, 0}, {"emptyset", 0x2205, 0, 0},
	{"varnothing", 0x2205, 0, 0}, {"angle", 0x2220, 0, 0}, {"degree", 0x00B0, 0, 0},
	{"prime", 0x2032, 0, 0}, {"dots", 0x2026, 0, 0}, {"ldots", 0x2026, 0, 0},
	{"cdots", 0x22EF, 0, 0}, {"vdots", 0x22EE, 0, 0}, {"ddots", 0x22F1, 0, 0},
	{"Re", 0x211C, 0, 0}, {"Im", 0x2111, 0, 0}, {"aleph", 0x2135, 0, 0},
	{"top", 0x22A4, 0, 0}, {"bot", 0x22A5, 0, 0}, {"neg", 0x00AC, 0, 0},
	{"lnot", 0x00AC, 0, 0}, {"hbar", 0x210F, 0, 0}, {"dag", 0x2020, 0, 0},
	{"ddag", 0x2021, 0, 0}, {"S", 0x00A7, 0, 0}, {"checkmark", 0x2713, 0, 0},
	/* Big operators: limits above/below in display style */
	{"sum", 0x2211, 6, 0}, {"prod", 0x220F, 6, 0}, {"coprod", 0x2210, 6, 0},
	{"bigcup", 0x22C3, 6, 0}, {"bigcap", 0x22C2, 6, 0}, {"bigoplus", 0x2A01, 6, 0},
	{"bigotimes", 0x2A02, 6, 0}, {"bigvee", 0x22C1, 6, 0}, {"bigwedge", 0x22C0, 6, 0},
	/* Integrals: side scripts */
	{"int", 0x222B, 7, 0}, {"iint", 0x222C, 7, 0}, {"iiint", 0x222D, 7, 0},
	{"oint", 0x222E, 7, 0}, {"oiint", 0x222F, 7, 0},
};

static const char* uprightOps[] = {
	"sin", "cos", "tan", "cot", "sec", "csc", "arcsin", "arccos", "arctan",
	"sinh", "cosh", "tanh", "coth", "log", "ln", "lg", "exp", "det", "dim",
	"gcd", "deg", "ker", "hom", "arg", "Pr", NULL
};

static const char* limitOps[] = {
	"lim", "max", "min", "sup", "inf", "limsup", "liminf", NULL
};

/* ------------------------------------------------------------------ */
/* Tokenizer                                                           */
/* ------------------------------------------------------------------ */
struct Token {
	enum Type { End, Char, Cmd, LBrace, RBrace, Caret, Underscore, Amp, NewRow,
			LBracket, RBracket };
	Type type;
	uint32_t ch;
	std::string cmd;
	std::string raw;
	Token(): type(End), ch(0) {}
};

static bool isAlphaChar(char c) {
	return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
}

static bool needsRawGroup(const std::string& cmd) {
	return cmd == "text" || cmd == "textrm" || cmd == "textbf" || cmd == "operatorname" ||
		cmd == "mbox" || cmd == "begin" || cmd == "end";
}

/* Read `{...}` verbatim (nested braces balanced), used by \text and
 * \begin/\end.  `i` points just past the command name. */
static bool readRawGroup(const std::string& s, size_t& i, std::string& out) {
	while(i < s.size() && (s[i] == ' ' || s[i] == '\t'))
		i++;
	if(i >= s.size() || s[i] != '{')
		return false;
	i++;
	int depth = 1;
	out.clear();
	while(i < s.size()) {
		char c = s[i++];
		if(c == '\\' && i < s.size()) {
			if(s[i] == '}' || s[i] == '{' || s[i] == '\\') {
				out += s[i++];
				continue;
			}
			out += c;
			continue;
		}
		if(c == '{') {
			depth++;
			out += c;
			continue;
		}
		if(c == '}') {
			depth--;
			if(depth == 0)
				return true;
			out += c;
			continue;
		}
		out += c;
	}
	return false;
}

static std::vector<Token> tokenize(const std::string& s) {
	std::vector<Token> out;
	size_t i = 0;
	while(i < s.size()) {
		unsigned char c = (unsigned char)s[i];
		if(c == ' ' || c == '\t' || c == '\r' || c == '\n') {
			i++;
			continue;
		}
		if(c == '%') {
			while(i < s.size() && s[i] != '\n')
				i++;
			continue;
		}
		if(c == '\\') {
			i++;
			if(i >= s.size())
				break;
			unsigned char n = (unsigned char)s[i];
			if(isAlphaChar((char)n)) {
				size_t st = i;
				while(i < s.size() && isAlphaChar(s[i]))
					i++;
				Token t;
				t.type = Token::Cmd;
				t.cmd = s.substr(st, i - st);
				if(needsRawGroup(t.cmd)) {
					std::string raw;
					size_t save = i;
					if(readRawGroup(s, i, raw))
						t.raw = raw;
					else
						i = save;
				}
				out.push_back(t);
			}
			else if(n == '\\') {
				i++;
				Token t;
				t.type = Token::NewRow;
				out.push_back(t);
			}
			else {
				i++;
				Token t;
				t.type = Token::Cmd;
				t.cmd = s.substr(i - 1, 1);
				out.push_back(t);
			}
			continue;
		}
		switch(c) {
			case '{': { i++; Token t; t.type = Token::LBrace; out.push_back(t); continue; }
			case '}': { i++; Token t; t.type = Token::RBrace; out.push_back(t); continue; }
			case '^': { i++; Token t; t.type = Token::Caret; out.push_back(t); continue; }
			case '_': { i++; Token t; t.type = Token::Underscore; out.push_back(t); continue; }
			case '&': { i++; Token t; t.type = Token::Amp; out.push_back(t); continue; }
			case '[': { i++; Token t; t.type = Token::LBracket; out.push_back(t); continue; }
			case ']': { i++; Token t; t.type = Token::RBracket; out.push_back(t); continue; }
			default: break;
		}
		uint32_t cp = 0;
		int len = utf8Decode(s.c_str() + i, cp);
		if(len <= 0)
			len = 1;
		i += (size_t)len;
		Token t;
		t.type = Token::Char;
		t.ch = cp;
		out.push_back(t);
	}
	Token e;
	e.type = Token::End;
	out.push_back(e);
	return out;
}

/* ------------------------------------------------------------------ */
/* Layout helpers                                                      */
/* ------------------------------------------------------------------ */
static BoxPtr makeFrac(BoxPtr num, BoxPtr den, int size, bool showBar) {
	if(num == NULL)
		num = spaceBox(0);
	if(den == NULL)
		den = spaceBox(0);
	BoxPtr box = make_shared<Box>(Box::Frac);
	box->fontSize = size;
	int axis = std::max(3, size * 3 / 10);
	int bar = showBar ? std::max(1, size / 14) : 0;
	int gap = std::max(2, size / 8);
	int side = std::max(2, size / 8);
	int w = std::max(num->width, den->width) + side * 2;
	int numBaseY = -(axis + bar / 2 + gap + num->descent);
	int denTopY = -(axis - bar / 2) + gap;
	int denBaseY = denTopY + den->ascent;
	box->align = -axis;
	box->thickness = bar;
	box->gap = gap;
	box->children.push_back(num);
	box->children.push_back(den);
	box->childX.push_back((w - num->width) / 2);
	box->childX.push_back((w - den->width) / 2);
	box->childY.push_back(numBaseY);
	box->childY.push_back(denBaseY);
	int top = numBaseY - num->ascent;
	int bottom = denBaseY + den->descent;
	box->width = w;
	box->ascent = -top > 0 ? -top : 0;
	box->descent = bottom > 0 ? bottom : 0;
	return box;
}

static BoxPtr makeSqrt(BoxPtr content, BoxPtr index, int size) {
	if(content == NULL)
		content = spaceBox(0);
	BoxPtr box = make_shared<Box>(Box::Sqrt);
	box->fontSize = size;
	int pad = std::max(2, size / 10);
	int thick = std::max(1, size / 14);
	int rw = std::max(7, size / 2);
	int gap = std::max(2, size / 8);
	int indexW = index != NULL ? (index->width + 1) : 0;
	int top = -(content->ascent + pad);
	box->children.push_back(content);
	box->childX.push_back(indexW + rw + gap);
	box->childY.push_back(0);
	if(index != NULL) {
		box->children.push_back(index);
		box->childX.push_back(0);
		box->childY.push_back(top + index->ascent);
	}
	box->width = indexW + rw + gap + content->width + 1;
	box->ascent = -top;
	box->descent = content->descent > 1 ? content->descent : 1;
	box->gap = rw;
	box->thickness = thick;
	box->padL = indexW;
	return box;
}

static BoxPtr makeDelim(const std::string& left, BoxPtr content, const std::string& right,
		int size, font_t* font) {
	if(content == NULL)
		content = spaceBox(0);
	int height = std::max(content->height(), size);
	int lw = delimWidth(left, height, size, font);
	int rw = delimWidth(right, height, size, font);
	int gap = std::max(1, size / 16);
	BoxPtr box = make_shared<Box>(Box::Delim);
	box->fontSize = size;
	box->text = left;
	box->text2 = right;
	box->children.push_back(content);
	int leftOffset = lw + (left.empty() ? 0 : gap);
	box->childX.push_back(leftOffset);
	box->childY.push_back(0);
	box->width = leftOffset + content->width + (right.empty() ? 0 : gap) + rw;
	box->ascent = content->ascent;
	box->descent = content->descent;
	int minAsc = size * 6 / 10;
	int minDesc = size / 5;
	if(box->ascent < minAsc)
		box->ascent = minAsc;
	if(box->descent < minDesc)
		box->descent = minDesc;
	return box;
}

static BoxPtr makeScripts(BoxPtr base, BoxPtr sup, BoxPtr sub, int size, bool display) {
	bool limits = (base->role == 1 && display);
	BoxPtr box = make_shared<Box>(limits ? Box::Limits : Box::Scripts);
	box->fontSize = size;
	int supW = sup != NULL ? sup->width : 0;
	int subW = sub != NULL ? sub->width : 0;
	box->children.push_back(base);
	box->children.push_back(sup);
	box->children.push_back(sub);
	box->childX.assign(3, 0);
	box->childY.assign(3, 0);
	if(limits) {
		int gap = std::max(1, size / 8);
		int w = base->width;
		if(supW > w) w = supW;
		if(subW > w) w = subW;
		int top = -base->ascent;
		int bottom = base->descent;
		box->childX[0] = (w - base->width) / 2;
		box->childY[0] = 0;
		if(sup != NULL) {
			int supBase = -(base->ascent + gap) - sup->descent;
			box->childX[1] = (w - sup->width) / 2;
			box->childY[1] = supBase;
			int t = supBase - sup->ascent;
			if(t < top) top = t;
		}
		if(sub != NULL) {
			int subBase = base->descent + gap + sub->ascent;
			box->childX[2] = (w - sub->width) / 2;
			box->childY[2] = subBase;
			int b = subBase + sub->descent;
			if(b > bottom) bottom = b;
		}
		box->width = w;
		box->ascent = -top > 0 ? -top : 0;
		box->descent = bottom > 0 ? bottom : 0;
		return box;
	}
	int bs = base->fontSize > 0 ? base->fontSize : size;
	int scriptGap = std::max(1, bs / 14);
	int top = -base->ascent;
	int bottom = base->descent;
	box->childX[0] = 0;
	box->childY[0] = 0;
	int scriptX = base->width + scriptGap;
	int scriptsW = supW > subW ? supW : subW;
	if(sup != NULL) {
		int supBase = -(bs * 42 / 100) - sup->descent;
		box->childX[1] = scriptX + (scriptsW - supW) / 2;
		box->childY[1] = supBase;
		int t = supBase - sup->ascent;
		if(t < top) top = t;
	}
	if(sub != NULL) {
		int subBase = (bs * 18 / 100) + sub->ascent;
		box->childX[2] = scriptX + (scriptsW - subW) / 2;
		box->childY[2] = subBase;
		int b = subBase + sub->descent;
		if(b > bottom) bottom = b;
	}
	box->width = base->width + (scriptsW > 0 ? scriptGap + scriptsW : 0);
	box->ascent = -top > 0 ? -top : 0;
	box->descent = bottom > 0 ? bottom : 0;
	return box;
}

static BoxPtr makeAccent(BoxPtr content, int type, int size) {
	if(content == NULL)
		content = spaceBox(0);
	BoxPtr box = make_shared<Box>(Box::Accent);
	box->fontSize = size;
	box->align = type;
	box->thickness = std::max(1, size / 14);
	int space = (type == 0) ? std::max(5, size / 3) : std::max(3, size / 5);
	box->children.push_back(content);
	box->childX.push_back(0);
	box->childY.push_back(0);
	box->width = content->width;
	if(type == 2) { /* underline */
		box->ascent = content->ascent;
		box->descent = content->descent + space;
	}
	else {
		box->ascent = content->ascent + space;
		box->descent = content->descent;
	}
	box->gap = space;
	return box;
}

static BoxPtr makeMatrix(const std::string& env, std::vector<std::vector<BoxPtr> >& rows,
		int size, font_t* font) {
	int nrows = (int)rows.size();
	int ncols = 0;
	for(int r = 0; r < nrows; r++)
		if((int)rows[r].size() > ncols) ncols = (int)rows[r].size();
	if(nrows <= 0 || ncols <= 0) {
		BoxPtr empty = make_shared<Box>(Box::Row);
		empty->fontSize = size;
		return empty;
	}
	std::vector<int> colW((size_t)ncols, 0);
	std::vector<int> rowAsc((size_t)nrows, 0), rowDesc((size_t)nrows, 0);
	for(int r = 0; r < nrows; r++) {
		for(int c = 0; c < (int)rows[r].size(); c++) {
			BoxPtr cell = rows[r][c];
			if(cell == NULL)
				continue;
			if(cell->width > colW[c]) colW[c] = cell->width;
			if(cell->ascent > rowAsc[r]) rowAsc[r] = cell->ascent;
			if(cell->descent > rowDesc[r]) rowDesc[r] = cell->descent;
		}
	}
	int colGap = std::max(8, size * 55 / 100);
	int rowGap = std::max(5, size * 30 / 100);
	int cw = 0;
	for(int c = 0; c < ncols; c++)
		cw += colW[c] + (c > 0 ? colGap : 0);
	int ch = 0;
	for(int r = 0; r < nrows; r++)
		ch += rowAsc[r] + rowDesc[r] + (r > 0 ? rowGap : 0);

	bool paren = (env == "pmatrix" || env == "binom");
	bool bracket = (env == "bmatrix");
	bool brace = (env == "Bmatrix");
	bool bars = (env == "vmatrix" || env == "Vmatrix");
	std::string ld = paren ? "(" : bracket ? "[" : brace ? "{" : bars ? "|" : "";
	std::string rd = paren ? ")" : bracket ? "]" : brace ? "}" : bars ? "|" : "";
	int lw = ld.empty() ? 0 : delimWidth(ld, ch, size, font);
	int rw = rd.empty() ? 0 : delimWidth(rd, ch, size, font);

	BoxPtr box = make_shared<Box>(Box::Matrix);
	box->fontSize = size;
	box->text = env;
	box->align = lw;   /* left delimiter width */
	box->gap = rw;     /* right delimiter width */
	box->width = lw + cw + rw;
	int lift = size / 10;
	int top = -(ch / 2) - lift;
	std::vector<int> colX((size_t)ncols, 0);
	int x = lw;
	for(int c = 0; c < ncols; c++) {
		colX[c] = x;
		x += colW[c] + colGap;
	}
	int rowY = top;
	for(int r = 0; r < nrows; r++) {
		int rowBaseline = rowY + rowAsc[r];
		for(int c = 0; c < (int)rows[r].size(); c++) {
			BoxPtr cell = rows[r][c];
			if(cell == NULL)
				continue;
			box->children.push_back(cell);
			box->childX.push_back(colX[c] + (colW[c] - cell->width) / 2);
			box->childY.push_back(rowBaseline);
		}
		rowY += rowAsc[r] + rowDesc[r] + (r > 0 ? rowGap : 0);
	}
	int bottom = top + ch;
	box->ascent = -top > 0 ? -top : 0;
	box->descent = bottom > 0 ? bottom : 0;
	return box;
}

/* ------------------------------------------------------------------ */
/* Parser                                                              */
/* ------------------------------------------------------------------ */
class Parser {
	std::vector<Token> toks;
	size_t pos;
	int baseSize;
	bool display;
	font_t* font;
	bool forceBold;
	bool forceUpright;
	bool forceItalic;
	int depth;

	int styleSize(int style) {
		if(style <= 1)
			return baseSize;
		if(style == 2)
			return (int)(baseSize * 0.72f + 0.5f);
		return (int)(baseSize * 0.56f + 0.5f);
	}
	Token& peek() { return toks[pos]; }
	Token next() { return toks[pos++]; }
	bool atEnd() { return pos >= toks.size() || toks[pos].type == Token::End; }

	BoxPtr parseSequence(int style, bool stopBracket) {
		BoxPtr row = make_shared<Box>(Box::Row);
		int size = styleSize(style);
		int guard = 0;
		while(!atEnd() && guard++ < 20000) {
			Token& t = peek();
			if(t.type == Token::RBrace)
				break;
			if(t.type == Token::Amp || t.type == Token::NewRow)
				break;
			if(stopBracket && t.type == Token::RBracket)
				break;
			if(t.type == Token::Cmd && (t.cmd == "right" || t.cmd == "end"))
				break;
			BoxPtr atom = parseAtomWithScripts(style);
			if(atom != NULL)
				appendChild(row, atom);
		}
		finishRow(row, size);
		return row;
	}

	BoxPtr parseArg(int style) {
		if(atEnd())
			return make_shared<Box>(Box::Row);
		if(peek().type == Token::LBrace) {
			next();
			BoxPtr b = parseSequence(style, false);
			if(peek().type == Token::RBrace)
				next();
			return b;
		}
		return parseAtom(style);
	}

	BoxPtr parseScriptArg(int style) {
		int ss = style < 2 ? 2 : 3;
		if(atEnd())
			return NULL;
		if(peek().type == Token::LBrace) {
			next();
			BoxPtr b = parseSequence(ss, false);
			if(peek().type == Token::RBrace)
				next();
			return b;
		}
		return parseAtom(ss);
	}

	BoxPtr parseAtomWithScripts(int style) {
		BoxPtr base = parseAtom(style);
		if(base == NULL)
			return NULL;
		BoxPtr sup;
		BoxPtr sub;
		bool hasSup = false;
		bool hasSub = false;
		int guard = 0;
		while(!atEnd() && guard++ < 64) {
			Token& t = peek();
			if(t.type == Token::Caret) {
				next();
				BoxPtr s = parseScriptArg(style);
				if(s != NULL) {
					if(!hasSup) {
						sup = s;
					}
					else {
						BoxPtr r = make_shared<Box>(Box::Row);
						appendChild(r, sup);
						appendChild(r, s);
						finishRow(r, styleSize(2));
						sup = r;
					}
					hasSup = true;
				}
			}
			else if(t.type == Token::Underscore) {
				next();
				BoxPtr s = parseScriptArg(style);
				if(s != NULL) {
					if(!hasSub) {
						sub = s;
					}
					else {
						BoxPtr r = make_shared<Box>(Box::Row);
						appendChild(r, sub);
						appendChild(r, s);
						finishRow(r, styleSize(2));
						sub = r;
					}
					hasSub = true;
				}
			}
			else if(t.type == Token::Char && t.ch == '\'') {
				next();
				BoxPtr pr = glyphBox(utf8Encode(0x2032), styleSize(2), false, forceBold, font);
				if(!hasSup) {
					sup = pr;
				}
				else {
					BoxPtr r = make_shared<Box>(Box::Row);
					appendChild(r, sup);
					appendChild(r, pr);
					finishRow(r, styleSize(2));
					sup = r;
				}
				hasSup = true;
			}
			else {
				break;
			}
		}
		if(!hasSup && !hasSub)
			return base;
		return makeScripts(base, hasSup ? sup : NULL, hasSub ? sub : NULL, styleSize(style), display);
	}

	BoxPtr charAtom(uint32_t cp, int style) {
		int size = styleSize(style);
		uint32_t disp = cp;
		int cls = 0;
		bool italic = false;
		if(cp == '-') { disp = 0x2212; cls = 1; }
		else if(cp == '*') { disp = 0x2217; cls = 1; }
		else if(cp == '+') cls = 1;
		else if(cp == '=' || cp == '<' || cp == '>' || cp == ':') cls = 2;
		else if(cp == ',' || cp == ';') cls = 5;
		else if((cp >= 'a' && cp <= 'z') || (cp >= 'A' && cp <= 'Z')) italic = true;
		else if(cp >= 0x80) {
			if(cp == 0x2212 || cp == 0x00D7 || cp == 0x00B7 || cp == 0x00F7 || cp == 0x00B1) cls = 1;
			else if(cp == 0x2264 || cp == 0x2265 || cp == 0x2260 || cp == 0x2248 ||
					cp == 0x2261 || cp == 0x2192 || cp == 0x2190 || cp == 0x21D2) cls = 2;
			else if(cp == 0x2026) cls = 0;
		}
		if(forceUpright) italic = false;
		if(forceItalic) italic = true;
		BoxPtr b = glyphBox(utf8Encode(disp), size, italic, forceBold, font);
		if(cls == 1)
			return padded(b, size * 16 / 100, size * 16 / 100);
		if(cls == 2)
			return padded(b, size * 24 / 100, size * 24 / 100);
		if(cls == 5)
			return padded(b, 0, size * 15 / 100);
		return b;
	}

	std::string readDelim() {
		if(atEnd())
			return "";
		Token t = next();
		if(t.type == Token::Char) {
			if(t.ch == '.')
				return "";
			return utf8Encode(t.ch);
		}
		if(t.type == Token::Cmd) {
			const std::string& c = t.cmd;
			if(c == "{" || c == "lbrace")
				return "{";
			if(c == "}" || c == "rbrace")
				return "}";
			if(c == "|" || c == "vert")
				return "|";
			if(c == "Vert" || c == "lVert" || c == "rVert")
				return "\xE2\x80\x96";
			if(c == "langle")
				return "<";
			if(c == "rangle")
				return ">";
			if(c == "lfloor" || c == "rfloor")
				return "[";
			if(c == "lceil" || c == "rceil")
				return "]";
			if(c == "backslash")
				return "\\";
			return "";
		}
		return "";
	}

	BoxPtr parseMatrix(const std::string& env, int style) {
		int size = styleSize(style);
		std::vector<std::vector<BoxPtr> > rows;
		rows.push_back(std::vector<BoxPtr>());
		int guard = 0;
		while(!atEnd() && guard++ < 5000) {
			BoxPtr cell = parseSequence(style, false);
			rows.back().push_back(cell);
			Token& t = peek();
			if(t.type == Token::Amp) {
				next();
				continue;
			}
			if(t.type == Token::NewRow) {
				next();
				rows.push_back(std::vector<BoxPtr>());
				continue;
			}
			if(t.type == Token::Cmd && t.cmd == "end") {
				next();
				break;
			}
			break;
		}
		/* drop a trailing empty row produced by `\\` before \end */
		if(rows.size() > 1) {
			std::vector<BoxPtr>& lastRow = rows.back();
			if(lastRow.size() == 1 && lastRow[0] != NULL && lastRow[0]->width == 0 &&
					lastRow[0]->children.empty())
				rows.pop_back();
		}
		return makeMatrix(env, rows, size, font);
	}

	BoxPtr commandAtom(const Token& t, int style) {
		int size = styleSize(style);
		const std::string& cmd = t.cmd;
		if(cmd == "frac" || cmd == "dfrac" || cmd == "tfrac") {
			int cs;
			if(cmd == "dfrac")
				cs = 1;
			else if(cmd == "tfrac")
				cs = style >= 2 ? 3 : 2;
			else
				cs = style == 0 ? 1 : (style < 2 ? 2 : 3);
			BoxPtr num = parseArg(cs);
			BoxPtr den = parseArg(cs);
			return makeFrac(num, den, size, true);
		}
		if(cmd == "binom") {
			int cs = style == 0 ? 1 : (style < 2 ? 2 : 3);
			BoxPtr num = parseArg(cs);
			BoxPtr den = parseArg(cs);
			BoxPtr frac = makeFrac(num, den, size, false);
			return makeDelim("(", frac, ")", size, font);
		}
		if(cmd == "sqrt") {
			BoxPtr index;
			if(peek().type == Token::LBracket) {
				next();
				index = parseSequence(2, true);
				if(peek().type == Token::RBracket)
					next();
			}
			BoxPtr content = parseArg(style);
			return makeSqrt(content, index, size);
		}
		if(cmd == "left") {
			std::string ld = readDelim();
			BoxPtr content = parseSequence(style, false);
			if(peek().type == Token::Cmd && peek().cmd == "right") {
				next();
				std::string rd = readDelim();
				return makeDelim(ld, content, rd, size, font);
			}
			return makeDelim(ld, content, "", size, font);
		}
		if(cmd == "right")
			return NULL;
		if(cmd == "begin")
			return parseMatrix(t.raw, style);
		if(cmd == "end")
			return NULL;
		if(cmd == "text" || cmd == "textrm" || cmd == "operatorname" || cmd == "mbox") {
			BoxPtr b = glyphBox(t.raw, size, false, forceBold, font);
			return b;
		}
		if(cmd == "textbf") {
			bool old = forceBold;
			forceBold = true;
			BoxPtr b = parseArg(style);
			forceBold = old;
			return b;
		}
		if(cmd == "mathrm" || cmd == "mathbb" || cmd == "mathcal" || cmd == "mathscr") {
			bool old = forceUpright;
			forceUpright = true;
			BoxPtr b = parseArg(style);
			forceUpright = old;
			return b;
		}
		if(cmd == "mathbf") {
			bool oldB = forceBold;
			bool oldU = forceUpright;
			forceBold = true;
			forceUpright = true;
			BoxPtr b = parseArg(style);
			forceBold = oldB;
			forceUpright = oldU;
			return b;
		}
		if(cmd == "mathit") {
			bool old = forceItalic;
			forceItalic = true;
			BoxPtr b = parseArg(style);
			forceItalic = old;
			return b;
		}
		if(cmd == "vec" || cmd == "bar" || cmd == "overline" || cmd == "underline" ||
				cmd == "hat" || cmd == "widehat" || cmd == "tilde" || cmd == "widetilde" ||
				cmd == "dot" || cmd == "ddot") {
			int type = 1;
			if(cmd == "vec") type = 0;
			else if(cmd == "bar" || cmd == "overline") type = 1;
			else if(cmd == "underline") type = 2;
			else if(cmd == "hat" || cmd == "widehat") type = 3;
			else if(cmd == "tilde" || cmd == "widetilde") type = 4;
			else if(cmd == "dot") type = 5;
			else if(cmd == "ddot") type = 6;
			BoxPtr content = parseArg(style);
			return makeAccent(content, type, size);
		}
		if(cmd == ",")
			return spaceBox(std::max(2, size / 6));
		if(cmd == ":")
			return spaceBox(std::max(2, size / 4));
		if(cmd == ";")
			return spaceBox(std::max(3, size / 3));
		if(cmd == "!")
			return spaceBox(0);
		if(cmd == " " || cmd == "space")
			return spaceBox(std::max(3, size / 3));
		if(cmd == "quad")
			return spaceBox(size);
		if(cmd == "qquad")
			return spaceBox(size * 2);
		if(cmd == "displaystyle" || cmd == "textstyle" || cmd == "scriptstyle" ||
				cmd == "scriptscriptstyle" || cmd == "limits" || cmd == "nolimits" ||
				cmd == "left." || cmd == "right.")
			return NULL;
		/* upright operator names */
		for(int i = 0; uprightOps[i] != NULL; i++) {
			if(cmd == uprightOps[i]) {
				BoxPtr b = glyphBox(cmd, size, false, forceBold, font);
				return padded(b, size / 12, size / 10);
			}
		}
		for(int i = 0; limitOps[i] != NULL; i++) {
			if(cmd == limitOps[i]) {
				BoxPtr b = glyphBox(cmd, size, false, false, font);
				b->role = 1;
				return padded(b, size / 12, size / 12);
			}
		}
		/* symbol table lookup */
		for(size_t i = 0; i < sizeof(symTable) / sizeof(symTable[0]); i++) {
			if(cmd == symTable[i].cmd) {
				const SymDef& sd = symTable[i];
				if(sd.cls == 6) {
					int fs = display ? (size * 19 / 10) : (size * 12 / 10);
					if(fs < 10) fs = 10;
					BoxPtr b = glyphBox(utf8Encode(sd.cp), fs, false, false, font);
					b->role = 1;
					return b;
				}
				if(sd.cls == 7) {
					int fs = display ? (size * 18 / 10) : (size * 13 / 10);
					if(fs < 10) fs = 10;
					BoxPtr b = glyphBox(utf8Encode(sd.cp), fs, false, false, font);
					b->role = 2;
					return b;
				}
				bool italic = sd.italic != 0;
				if(forceUpright) italic = false;
				if(forceItalic) italic = true;
				BoxPtr b = glyphBox(utf8Encode(sd.cp), size, italic, forceBold, font);
				if(sd.cls == 1)
					return padded(b, size * 16 / 100, size * 16 / 100);
				if(sd.cls == 2)
					return padded(b, size * 24 / 100, size * 24 / 100);
				if(sd.cls == 5)
					return padded(b, 0, size * 15 / 100);
				return b;
			}
		}
		/* unknown command: render its name upright so the formula remains readable */
		BoxPtr b = glyphBox(cmd, size, false, forceBold, font);
		return b;
	}

	BoxPtr parseAtom(int style) {
		if(atEnd())
			return NULL;
		Token t = next();
		if(t.type == Token::LBrace) {
			BoxPtr seq = parseSequence(style, false);
			if(peek().type == Token::RBrace)
				next();
			return seq;
		}
		if(t.type == Token::Char)
			return charAtom(t.ch, style);
		if(t.type == Token::Cmd)
			return commandAtom(t, style);
		return NULL;
	}
public:
	Parser(const std::string& s, int fontSize, bool disp, font_t* f)
		: pos(0), baseSize(fontSize), display(disp), font(f),
		  forceBold(false), forceUpright(false), forceItalic(false), depth(0) {
		toks = tokenize(s);
	}
	BoxPtr parse() {
		BoxPtr row = parseSequence(0, false);
		finishRow(row, styleSize(0));
		return row;
	}
};

BoxPtr parse(const std::string& tex, int fontSize, bool display, font_t* font) {
	Parser p(tex, fontSize, display, font);
	return p.parse();
}

/* ------------------------------------------------------------------ */
/* Drawing                                                             */
/* ------------------------------------------------------------------ */
static void drawBox(graph_t* g, const Box* box, int x, int baselineY,
		uint32_t color, font_t* font) {
	if(box == NULL)
		return;
	int i;
	switch(box->kind) {
	case Box::Glyph: {
		Metrics m = fontMetrics(font, box->fontSize);
		int top = baselineY - m.ascent;
		const char* p = box->text.c_str();
		int penX = x + box->padL;
		while(*p != 0) {
			uint32_t cp = 0;
			int len = utf8Decode(p, cp);
			if(len <= 0)
				break;
			uint32_t adv = 0;
			graph_draw_unicode_font_ex(g, penX, top, cp, font, (uint32_t)box->fontSize,
					color, box->bold ? 1 : 0, box->italic ? 1 : 0, &adv, NULL);
			penX += (int)adv;
			p += len;
		}
		break;
	}
	case Box::Space:
		break;
	case Box::Rule:
		graph_fill_rect(g, x, baselineY + box->align, box->width, box->thickness, color);
		break;
	case Box::Row:
		for(i = 0; i < (int)box->children.size(); i++)
			if(box->children[i] != NULL)
				drawBox(g, box->children[i].get(), x + box->childX[i],
						baselineY + box->childY[i], color, font);
		break;
	case Box::Frac: {
		if(box->thickness > 0)
			graph_fill_rect(g, x, baselineY + box->align - box->thickness / 2,
					box->width, box->thickness, color);
		for(i = 0; i < (int)box->children.size(); i++)
			if(box->children[i] != NULL)
				drawBox(g, box->children[i].get(), x + box->childX[i],
						baselineY + box->childY[i], color, font);
		break;
	}
	case Box::Sqrt: {
		for(i = 0; i < (int)box->children.size(); i++)
			if(box->children[i] != NULL)
				drawBox(g, box->children[i].get(), x + box->childX[i],
						baselineY + box->childY[i], color, font);
		int top = baselineY - box->ascent;
		int bottom = baselineY + box->descent;
		int lx = x + box->padL;
		int rw = box->gap;
		int cx = x + box->childX[0];
		int th = box->thickness > 0 ? box->thickness : 1;
		graph_fill_rect(g, cx - th, top, (x + box->width) - (cx - th), th, color);
		int h = bottom - top;
		int p0x = lx, p0y = top + h * 62 / 100;
		int p1x = lx + rw / 3, p1y = top + h * 50 / 100;
		int p2x = lx + rw * 2 / 3, p2y = bottom;
		int p3x = lx + rw, p3y = top;
		graph_wline(g, p0x, p0y, p1x, p1y, th, color);
		graph_wline(g, p1x, p1y, p2x, p2y, th, color);
		graph_wline(g, p2x, p2y, p3x, p3y, th, color);
		/* extend the top link to the overline */
		graph_fill_rect(g, p3x, top, 2, th, color);
		break;
	}
	case Box::Scripts:
	case Box::Limits:
		for(i = 0; i < (int)box->children.size(); i++)
			if(box->children[i] != NULL)
				drawBox(g, box->children[i].get(), x + box->childX[i],
						baselineY + box->childY[i], color, font);
		break;
	case Box::Delim: {
		for(i = 0; i < (int)box->children.size(); i++)
			if(box->children[i] != NULL)
				drawBox(g, box->children[i].get(), x + box->childX[i],
						baselineY + box->childY[i], color, font);
		int centerY = baselineY + (box->descent - box->ascent) / 2;
		int height = box->height();
		drawDelimiter(g, box->text, x, centerY, height, box->fontSize, color, font);
		if(!box->text2.empty()) {
			int rw = delimWidth(box->text2, std::max(height, box->fontSize), box->fontSize, font);
			drawDelimiter(g, box->text2, x + box->width - rw, centerY, height,
					box->fontSize, color, font);
		}
		break;
	}
	case Box::Matrix: {
		for(i = 0; i < (int)box->children.size(); i++)
			if(box->children[i] != NULL)
				drawBox(g, box->children[i].get(), x + box->childX[i],
						baselineY + box->childY[i], color, font);
		const std::string& env = box->text;
		std::string ld, rd;
		if(env == "pmatrix") { ld = "("; rd = ")"; }
		else if(env == "bmatrix") { ld = "["; rd = "]"; }
		else if(env == "Bmatrix") { ld = "{"; rd = "}"; }
		else if(env == "vmatrix" || env == "Vmatrix") { ld = "|"; rd = "|"; }
		else if(env == "binom") { ld = "("; rd = ")"; }
		if(!ld.empty()) {
			int centerY = baselineY + (box->descent - box->ascent) / 2;
			int height = box->height();
			drawDelimiter(g, ld, x, centerY, height, box->fontSize, color, font);
			drawDelimiter(g, rd, x + box->width - box->gap, centerY, height,
					box->fontSize, color, font);
		}
		break;
	}
	case Box::Accent: {
		for(i = 0; i < (int)box->children.size(); i++)
			if(box->children[i] != NULL)
				drawBox(g, box->children[i].get(), x + box->childX[i],
						baselineY + box->childY[i], color, font);
		int th = box->thickness > 0 ? box->thickness : 1;
		int top = baselineY - box->ascent;
		int cx = x + box->width / 2;
		int type = box->align;
		if(type == 0) { /* vector arrow */
			int y = top + box->gap * 2 / 3;
			int l = x + 1, r = x + box->width - 2;
			if(r <= l) r = l + 2;
			graph_wline(g, l, y, r, y, th, color);
			int ah = std::max(4, box->fontSize / 4);
			graph_wline(g, r - ah, y - ah / 2, r + 1, y, th, color);
			graph_wline(g, r - ah, y + ah / 2, r + 1, y, th, color);
		}
		else if(type == 1) { /* overline / bar */
			int y = top + 1;
			graph_fill_rect(g, x, y, box->width, th, color);
		}
		else if(type == 2) { /* underline */
			int y = baselineY + box->descent - th - 1;
			graph_fill_rect(g, x, y, box->width, th, color);
		}
		else if(type == 3) { /* hat */
			int y = top + 2;
			int hw = std::max(3, box->width / 4);
			if(cx + hw > x + box->width)
				hw = box->width / 2;
			graph_wline(g, cx - hw, y + hw, cx, y, th, color);
			graph_wline(g, cx, y, cx + hw, y + hw, th, color);
		}
		else if(type == 4) { /* tilde */
			int y = top + box->gap / 2;
			int w = std::max(6, box->width);
			int seg = w / 4;
			int x0 = cx - w / 2;
			graph_wline(g, x0, y + 1, x0 + seg, y - 1, th, color);
			graph_wline(g, x0 + seg, y - 1, x0 + seg * 2, y + 1, th, color);
			graph_wline(g, x0 + seg * 2, y + 1, x0 + seg * 3, y - 1, th, color);
			graph_wline(g, x0 + seg * 3, y - 1, x0 + seg * 4, y + 1, th, color);
		}
		else if(type == 5 || type == 6) { /* dot / ddot */
			int r = std::max(1, box->fontSize / 14);
			int y = top + box->gap / 2 + r;
			if(type == 5)
				graph_fill_circle(g, cx, y, r, color);
			else {
				graph_fill_circle(g, cx - r * 2, y, r, color);
				graph_fill_circle(g, cx + r * 2, y, r, color);
			}
		}
		break;
	}
	}
}

void draw(graph_t* g, const Box* box, int x, int baselineY, uint32_t color, font_t* font) {
	drawBox(g, box, x, baselineY, color, font);
}

}
}
