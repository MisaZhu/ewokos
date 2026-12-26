/* Markdown.cc -- Markdown parsing, layout and rendering widget.
 *
 * Supported syntax (CommonMark + GFM subset):
 *   - ATX / setext headings, paragraphs, hard/soft line breaks
 *   - **strong**, *emphasis*, ***both***, ~~strike~~, `code spans`, escapes
 *   - links [text](url "title"), images ![alt](src), autolinks, <br>
 *   - fenced (``` / ~~~) and indented code blocks, block quotes
 *   - bullet / ordered / task lists, nested lists
 *   - GFM tables with column alignment
 *   - thematic breaks
 *   - inline math $...$, \(...\) and display math $$...$$, \[...\], ```math
 *   - fenced ```svg diagrams and raw <svg> blocks rendered via libsvg
 */
#include <Widget/Markdown.h>
#include "MarkdownMath.h"
#include <Widget/ControlUtil.h>
#include <Widget/RootWidget.h>
#include <x++/X.h>
#include <x++/XTheme.h>
#include <graph/graph_image.h>
#include <ewoksys/keydef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <map>
#include <memory>
#include <vector>

using namespace std;

namespace Ewok {

/* ------------------------------------------------------------------ */
/* Colors and style flags                                              */
/* ------------------------------------------------------------------ */
enum {
	F_BOLD = 1,
	F_ITALIC = 2,
	F_CODE = 4,
	F_STRIKE = 8,
	F_LINK = 16
};

static const uint32_t COL_HEADING = 0xff0f172a;
static const uint32_t COL_MUTED = 0xff64748b;
static const uint32_t COL_LINK = 0xff2563eb;
static const uint32_t COL_CODE_BG = 0xff0f172a;
static const uint32_t COL_CODE_FG = 0xffe2e8f0;
static const uint32_t COL_CODE_LABEL = 0xff94a3b8;
static const uint32_t COL_INLINE_CODE_BG = 0xfff1f5f9;
static const uint32_t COL_INLINE_CODE_FG = 0xffbe185d;
static const uint32_t COL_QUOTE_BAR = 0xff818cf8;
static const uint32_t COL_QUOTE_TEXT = 0xff475569;
static const uint32_t COL_TABLE_BORDER = 0xffe2e8f0;
static const uint32_t COL_TABLE_HEAD_BG = 0xfff1f5f9;
static const uint32_t COL_TABLE_ALT_BG = 0xfff8fafc;
static const uint32_t COL_HR = 0xffe2e8f0;
static const uint32_t COL_ACCENT = 0xff6366f1;
static const uint32_t COL_PLACEHOLDER_BG = 0xfff1f5f9;
static const uint32_t COL_CHECK_BORDER = 0xff94a3b8;
static const uint32_t COL_SCROLL_TRACK = 0xffe2e8f0;
static const uint32_t COL_SCROLL_THUMB = 0xff94a3b8;

/* ------------------------------------------------------------------ */
/* String helpers                                                      */
/* ------------------------------------------------------------------ */
static bool isSpaceChar(char c) {
	return c == ' ' || c == '\t' || c == '\r';
}

static string trimLeft(const string& s) {
	size_t i = 0;
	while(i < s.size() && isSpaceChar(s[i]))
		i++;
	return s.substr(i);
}

static string trimRight(const string& s) {
	size_t n = s.size();
	while(n > 0 && isSpaceChar(s[n - 1]))
		n--;
	return s.substr(0, n);
}

static string trim(const string& s) {
	return trimRight(trimLeft(s));
}

static string toLowerStr(const string& s) {
	string o = s;
	for(size_t i = 0; i < o.size(); i++)
		if(o[i] >= 'A' && o[i] <= 'Z')
			o[i] = (char)(o[i] - 'A' + 'a');
	return o;
}

static bool startsWith(const string& s, const char* prefix) {
	size_t n = strlen(prefix);
	return s.size() >= n && s.compare(0, n, prefix) == 0;
}

static bool startsWithCI(const string& s, const char* prefix) {
	size_t n = strlen(prefix);
	if(s.size() < n)
		return false;
	for(size_t i = 0; i < n; i++) {
		char a = s[i], b = prefix[i];
		if(a >= 'A' && a <= 'Z') a = (char)(a - 'A' + 'a');
		if(b >= 'A' && b <= 'Z') b = (char)(b - 'A' + 'a');
		if(a != b)
			return false;
	}
	return true;
}

static bool isBlank(const string& s) {
	for(size_t i = 0; i < s.size(); i++)
		if(!isSpaceChar(s[i]))
			return false;
	return true;
}

static int leadingSpaces(const string& s) {
	int n = 0;
	for(size_t i = 0; i < s.size(); i++) {
		if(s[i] == ' ')
			n++;
		else if(s[i] == '\t')
			n += 4;
		else
			break;
	}
	return n;
}

/* Remove up to `n` leading columns of indentation. */
static string stripIndent(const string& s, int n) {
	int col = 0;
	size_t i = 0;
	while(i < s.size() && col < n) {
		if(s[i] == ' ') {
			col++;
			i++;
		}
		else if(s[i] == '\t') {
			col += 4;
			i++;
		}
		else
			break;
	}
	return s.substr(i);
}

static string firstWord(const string& s) {
	string t = trim(s);
	size_t i = 0;
	while(i < t.size() && !isSpaceChar(t[i]))
		i++;
	return t.substr(0, i);
}

static vector<string> splitLines(const string& src) {
	vector<string> lines;
	string cur;
	for(size_t i = 0; i < src.size(); i++) {
		char c = src[i];
		if(c == '\r')
			continue;
		if(c == '\n') {
			lines.push_back(cur);
			cur.clear();
			continue;
		}
		cur += c;
	}
	lines.push_back(cur);
	return lines;
}

static vector<int> tmpAlignsDummy;

/* ------------------------------------------------------------------ */
/* Inline model                                                        */
/* ------------------------------------------------------------------ */
struct Inline {
	enum Type { Text, Math, Image, Svg, Break } type;
	string text;    /* literal text, math source, image alt, or svg source */
	string src;     /* image path */
	string title;
	uint8_t flags;
	bool displayMath;
	Inline(): type(Text), flags(0), displayMath(false) {}
};

static void addTextInline(vector<Inline>& out, uint8_t flags, const string& text) {
	if(text.empty())
		return;
	if(!out.empty() && out.back().type == Inline::Text && out.back().flags == flags) {
		out.back().text += text;
		return;
	}
	Inline in;
	in.type = Inline::Text;
	in.flags = flags;
	in.text = text;
	out.push_back(in);
}

static void parseInline(const string& s, uint8_t flags, vector<Inline>& out);

static int findCloseBracket(const string& s, size_t open) {
	int depth = 1;
	size_t i = open + 1;
	while(i < s.size()) {
		char c = s[i];
		if(c == '\\' && i + 1 < s.size()) {
			i += 2;
			continue;
		}
		if(c == '[')
			depth++;
		else if(c == ']') {
			depth--;
			if(depth == 0)
				return (int)i;
		}
		i++;
	}
	return -1;
}

static bool parseLinkTail(const string& s, size_t openParen, size_t& endPos,
		string& dest, string& title) {
	if(openParen >= s.size() || s[openParen] != '(')
		return false;
	size_t i = openParen + 1;
	while(i < s.size() && isSpaceChar(s[i]))
		i++;
	dest.clear();
	if(i < s.size() && s[i] == '<') {
		i++;
		size_t st = i;
		while(i < s.size() && s[i] != '>')
			i++;
		if(i >= s.size())
			return false;
		dest = s.substr(st, i - st);
		i++;
	}
	else {
		size_t st = i;
		int pdepth = 0;
		while(i < s.size()) {
			char c = s[i];
			if(c == '\\' && i + 1 < s.size()) {
				i += 2;
				continue;
			}
			if(c == '(') {
				pdepth++;
			}
			else if(c == ')') {
				if(pdepth == 0)
					break;
				pdepth--;
			}
			else if(isSpaceChar(c))
				break;
			i++;
		}
		dest = s.substr(st, i - st);
	}
	while(i < s.size() && isSpaceChar(s[i]))
		i++;
	title.clear();
	if(i < s.size() && (s[i] == '"' || s[i] == '\'' || s[i] == '(')) {
		char q = s[i++];
		char close = q == '(' ? ')' : q;
		size_t st = i;
		while(i < s.size() && s[i] != close) {
			if(s[i] == '\\' && i + 1 < s.size()) {
				i++;
				if(s[i] == '(' || s[i] == ')')
					i++;
				continue;
			}
			i++;
		}
		if(i >= s.size())
			return false;
		title = s.substr(st, i - st);
		i++;
		while(i < s.size() && isSpaceChar(s[i]))
			i++;
	}
	if(i < s.size() && s[i] == ')') {
		endPos = i + 1;
		return true;
	}
	return false;
}

static int findEmphClose(const string& s, size_t start, char c, int n) {
	size_t i = start;
	while(i < s.size()) {
		if(s[i] == '\\') {
			i += 2;
			continue;
		}
		if(s[i] == c) {
			size_t j = i;
			while(j < s.size() && s[j] == c)
				j++;
			int cnt = (int)(j - i);
			if(cnt == n && i > start && s[i - 1] != ' ' && s[i - 1] != '\t' && s[i - 1] != '\n')
				return (int)i;
			i = j;
			continue;
		}
		i++;
	}
	return -1;
}

static bool isAlnumChar(char c) {
	return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9');
}

static bool isEscapable(char c) {
	static const char* punct = "\\`*_{}[]()#+-.!|~$<>:;,=\"'";
	return strchr(punct, c) != NULL;
}

static string findInlineClosing(const string& s, size_t start, const char* close) {
	size_t clen = strlen(close);
	size_t i = start;
	while(i + clen <= s.size()) {
		if(s[i] == '\\' && i + 1 < s.size()) {
			i += 2;
			continue;
		}
		if(s.compare(i, clen, close) == 0)
			return s.substr(0, 0); /* unused */
		i++;
	}
	return string();
}

static size_t findCloseToken(const string& s, size_t start, const char* close) {
	size_t clen = strlen(close);
	size_t i = start;
	while(i + clen <= s.size()) {
		if(s[i] == '\\' && i + 1 < s.size()) {
			i += 2;
			continue;
		}
		if(s.compare(i, clen, close) == 0)
			return i;
		i++;
	}
	return string::npos;
}

/* Decode one UTF-8 codepoint from s[i], returns bytes consumed. */
static int decodeUtf8(const string& s, size_t i, uint32_t& cp) {
	cp = 0;
	if(i >= s.size()) {
		cp = 0;
		return 0;
	}
	unsigned char c = (unsigned char)s[i];
	if(c < 0x80) {
		cp = c;
		return 1;
	}
	int len = 1;
	if((c & 0xE0) == 0xC0) { cp = c & 0x1F; len = 2; }
	else if((c & 0xF0) == 0xE0) { cp = c & 0x0F; len = 3; }
	else if((c & 0xF8) == 0xF0) { cp = c & 0x07; len = 4; }
	else { cp = 0xFFFD; return 1; }
	for(int k = 1; k < len; k++) {
		if(i + (size_t)k >= s.size()) { cp = 0xFFFD; return k; }
		unsigned char n = (unsigned char)s[i + (size_t)k];
		if((n & 0xC0) != 0x80) { cp = 0xFFFD; return k; }
		cp = (cp << 6) | (n & 0x3F);
	}
	return len;
}

static void parseInline(const string& s, uint8_t flags, vector<Inline>& out) {
	size_t i = 0;
	while(i < s.size()) {
		char c = s[i];
		/* backslash: math delimiters or escapes */
		if(c == '\\' && i + 1 < s.size()) {
			char n = s[i + 1];
			if(n == '(' || n == '[') {
				const char* close = n == '(' ? "\\)" : "\\]";
				size_t e = findCloseToken(s, i + 2, close);
				if(e != string::npos) {
					Inline in;
					in.type = Inline::Math;
					in.text = s.substr(i + 2, e - (i + 2));
					in.displayMath = (n == '[');
					out.push_back(in);
					i = e + 2;
					continue;
				}
			}
			if(isEscapable(n)) {
				string t;
				t += n;
				addTextInline(out, flags, t);
				i += 2;
				continue;
			}
			addTextInline(out, flags, "\\");
			i++;
			continue;
		}
		if(c == '\n') {
			if(i >= 2 && s[i - 1] == ' ' && s[i - 2] == ' ') {
				/* strip the two trailing spaces from the previous text */
				if(!out.empty() && out.back().type == Inline::Text) {
					string& t = out.back().text;
					while(!t.empty() && (t[t.size() - 1] == ' ' || t[t.size() - 1] == '\t'))
						t.erase(t.size() - 1);
					if(t.empty())
						out.pop_back();
				}
				Inline br;
				br.type = Inline::Break;
				out.push_back(br);
			}
			else {
				addTextInline(out, flags, " ");
			}
			i++;
			continue;
		}
		if(c == '`') {
			size_t j = i;
			while(j < s.size() && s[j] == '`')
				j++;
			int n = (int)(j - i);
			/* find matching run of exactly n backticks */
			size_t k = j;
			int found = -1;
			while(k < s.size()) {
				if(s[k] == '`') {
					size_t m = k;
					while(m < s.size() && s[m] == '`')
						m++;
					if((int)(m - k) == n) {
						found = (int)k;
						break;
					}
					k = m;
					continue;
				}
				k++;
			}
			if(found >= 0) {
				string content = s.substr(j, (size_t)found - j);
				for(size_t q = 0; q < content.size(); q++)
					if(content[q] == '\n')
						content[q] = ' ';
				bool allSpace = isBlank(content);
				if(!allSpace && !content.empty() && content[0] == ' ' && content[content.size() - 1] == ' ')
					content = content.substr(1, content.size() - 2);
				addTextInline(out, flags | F_CODE, content);
				i = (size_t)found + n;
				continue;
			}
			addTextInline(out, flags, s.substr(i, (size_t)n));
			i += (size_t)n;
			continue;
		}
		if(c == '!' && i + 1 < s.size() && s[i + 1] == '[') {
			int close = findCloseBracket(s, i + 1);
			if(close > 0 && (size_t)close + 1 < s.size() && s[(size_t)close + 1] == '(') {
				size_t endPos = 0;
				string dest, title;
				if(parseLinkTail(s, (size_t)close + 1, endPos, dest, title)) {
					Inline in;
					in.type = Inline::Image;
					in.text = s.substr(i + 2, (size_t)close - (i + 2));
					in.src = dest;
					in.title = title;
					in.flags = flags;
					out.push_back(in);
					i = endPos;
					continue;
				}
			}
			addTextInline(out, flags, "!");
			i++;
			continue;
		}
		if(c == '[') {
			int close = findCloseBracket(s, i);
			if(close > 0 && (size_t)close + 1 < s.size() && s[(size_t)close + 1] == '(') {
				size_t endPos = 0;
				string dest, title;
				if(parseLinkTail(s, (size_t)close + 1, endPos, dest, title)) {
					string label = s.substr(i + 1, (size_t)close - (i + 1));
					parseInline(label, flags | F_LINK, out);
					i = endPos;
					continue;
				}
			}
			addTextInline(out, flags, "[");
			i++;
			continue;
		}
		if(c == '<') {
			if(startsWithCI(s.substr(i), "<svg")) {
				size_t e = i + 4;
				bool found = false;
				while(e + 6 <= s.size()) {
					if(s[e] == '<' && startsWithCI(s.substr(e), "</svg>")) {
						e += 6;
						found = true;
						break;
					}
					e++;
				}
				if(found) {
					Inline in;
					in.type = Inline::Svg;
					in.text = s.substr(i, e - i);
					out.push_back(in);
					i = e;
					continue;
				}
			}
			if(startsWithCI(s.substr(i), "<br>") || startsWithCI(s.substr(i), "<br/>") ||
					startsWithCI(s.substr(i), "<br />")) {
				Inline br;
				br.type = Inline::Break;
				out.push_back(br);
				if(startsWithCI(s.substr(i), "<br />"))
					i += 6;
				else if(startsWithCI(s.substr(i), "<br/>"))
					i += 5;
				else
					i += 4;
				continue;
			}
			size_t gt = s.find('>', i + 1);
			if(gt != string::npos) {
				string inner = s.substr(i + 1, gt - i - 1);
				if(inner.find("://") != string::npos || startsWith(inner, "mailto:")) {
					Inline in;
					in.type = Inline::Text;
					in.flags = flags | F_LINK;
					in.text = inner;
					out.push_back(in);
					i = gt + 1;
					continue;
				}
				/* other tags: skip them */
				i = gt + 1;
				continue;
			}
		}
		if(c == '$') {
			if(i + 1 < s.size() && s[i + 1] == '$') {
				size_t e = findCloseToken(s, i + 2, "$$");
				if(e != string::npos) {
					Inline in;
					in.type = Inline::Math;
					in.text = s.substr(i + 2, e - (i + 2));
					in.displayMath = true;
					out.push_back(in);
					i = e + 2;
					continue;
				}
			}
			else {
				/* inline math: $...$ */
				if(i + 1 < s.size() && s[i + 1] != ' ' && s[i + 1] != '\t' && s[i + 1] != '\n') {
					size_t e = i + 1;
					bool found = false;
					while(e < s.size()) {
						if(s[e] == '\\' && e + 1 < s.size()) {
							e += 2;
							continue;
						}
						if(s[e] == '$') {
							if(s[e - 1] != ' ' && s[e - 1] != '\t' && s[e - 1] != '\n')
								found = true;
							break;
						}
						e++;
					}
					if(found) {
						Inline in;
						in.type = Inline::Math;
						in.text = s.substr(i + 1, e - (i + 1));
						in.displayMath = false;
						out.push_back(in);
						i = e + 1;
						continue;
					}
				}
			}
			addTextInline(out, flags, "$");
			i++;
			continue;
		}
		if(c == '~' && i + 1 < s.size() && s[i + 1] == '~') {
			size_t e = findCloseToken(s, i + 2, "~~");
			if(e != string::npos && e > i + 2) {
				parseInline(s.substr(i + 2, e - (i + 2)), flags | F_STRIKE, out);
				i = e + 2;
				continue;
			}
			addTextInline(out, flags, "~");
			i++;
			continue;
		}
		if(c == '*' || c == '_') {
			int run = 0;
			while(i + (size_t)run < s.size() && s[i + (size_t)run] == c)
				run++;
			bool intraword = (c == '_' && i > 0 && isAlnumChar(s[i - 1]));
			if(!intraword && run >= 3) {
				int e = findEmphClose(s, i + 3, c, 3);
				if(e > (int)i + 3) {
					parseInline(s.substr(i + 3, (size_t)e - (i + 3)), flags | F_BOLD | F_ITALIC, out);
					i = (size_t)e + 3;
					continue;
				}
			}
			if(!intraword && run >= 2) {
				int e = findEmphClose(s, i + 2, c, 2);
				if(e > (int)i + 2) {
					parseInline(s.substr(i + 2, (size_t)e - (i + 2)), flags | F_BOLD, out);
					i = (size_t)e + 2;
					continue;
				}
			}
			/* single emphasis */
			if(!intraword && run == 1 && i + 1 < s.size() && s[i + 1] != ' ' && s[i + 1] != '\t') {
				int e = findEmphClose(s, i + 1, c, 1);
				if(e > (int)i + 1) {
					parseInline(s.substr(i + 1, (size_t)e - (i + 1)), flags | F_ITALIC, out);
					i = (size_t)e + 1;
					continue;
				}
			}
			addTextInline(out, flags, s.substr(i, (size_t)run));
			i += (size_t)run;
			continue;
		}
		/* default: collect literal run up to the next special */
		size_t st = i;
		while(i < s.size()) {
			char ch = s[i];
			if(ch == '\\' || ch == '`' || ch == '[' || ch == '!' || ch == '<' ||
					ch == '$' || ch == '*' || ch == '_' || ch == '~' || ch == '\n')
				break;
			i++;
		}
		if(i == st) {
			addTextInline(out, flags, s.substr(i, 1));
			i++;
		}
		else {
			addTextInline(out, flags, s.substr(st, i - st));
		}
	}
	if(!out.empty() && out.back().type == Inline::Text) {
		string& t = out.back().text;
		while(!t.empty() && (t[t.size() - 1] == ' ' || t[t.size() - 1] == '\t'))
			t.erase(t.size() - 1);
		if(t.empty())
			out.pop_back();
	}
}

/* ------------------------------------------------------------------ */
/* Block model                                                         */
/* ------------------------------------------------------------------ */
struct Block {
	enum Type { Paragraph, Heading, Code, Quote, List, ListItem, Table, HR, MathBlock, SvgBlock } type;
	int level;
	bool ordered;
	bool task;
	bool taskChecked;
	int startNum;
	string text;
	string lang;
	string src;
	string title;
	vector<int> children;
	vector<vector<string> > rows;
	vector<int> aligns;
	vector<Inline> inlines;
	Block(): type(Paragraph), level(0), ordered(false), task(false), taskChecked(false), startNum(1) {}
};

static int addBlock(vector<Block>& arena, const Block& b) {
	arena.push_back(b);
	return (int)arena.size() - 1;
}

/* ------------------------------------------------------------------ */
/* Block parsing helpers                                               */
/* ------------------------------------------------------------------ */
static bool isFenceStart(const string& line, char& fc, int& flen, string& info) {
	size_t i = 0;
	int sp = 0;
	while(i < line.size() && line[i] == ' ' && sp < 3) { i++; sp++; }
	if(i >= line.size())
		return false;
	char c = line[i];
	if(c != '`' && c != '~')
		return false;
	int n = 0;
	while(i < line.size() && line[i] == c) { i++; n++; }
	if(n < 3)
		return false;
	fc = c;
	flen = n;
	info = trim(line.substr(i));
	return true;
}

static bool isFenceClose(const string& line, char fc, int flen) {
	size_t i = 0;
	int sp = 0;
	while(i < line.size() && line[i] == ' ' && sp < 3) { i++; sp++; }
	int n = 0;
	while(i < line.size() && line[i] == fc) { i++; n++; }
	if(n < flen)
		return false;
	while(i < line.size()) {
		if(line[i] != ' ' && line[i] != '\t')
			return false;
		i++;
	}
	return true;
}

static bool parseAtxHeading(const string& line, int& level, string& text) {
	size_t i = 0;
	int sp = 0;
	while(i < line.size() && line[i] == ' ' && sp < 3) { i++; sp++; }
	int lv = 0;
	while(i < line.size() && line[i] == '#') { lv++; i++; }
	if(lv < 1 || lv > 6)
		return false;
	if(i < line.size() && line[i] != ' ' && line[i] != '\t')
		return false;
	while(i < line.size() && (line[i] == ' ' || line[i] == '\t'))
		i++;
	string t = trimRight(line.substr(i));
	size_t e = t.size();
	while(e > 0 && t[e - 1] == '#')
		e--;
	if(e == 0)
		t.clear();
	else if(e < t.size() && (t[e - 1] == ' ' || t[e - 1] == '\t'))
		t = trimRight(t.substr(0, e));
	level = lv;
	text = t;
	return true;
}

static bool isThematicBreak(const string& line) {
	char ch = 0;
	int count = 0;
	for(size_t i = 0; i < line.size(); i++) {
		char c = line[i];
		if(c == ' ' || c == '\t')
			continue;
		if(c == '-' || c == '*' || c == '_') {
			if(ch == 0) ch = c;
			else if(c != ch) return false;
			count++;
		}
		else return false;
	}
	return count >= 3;
}

static int setextLevel(const string& line) {
	size_t i = 0;
	int sp = 0;
	while(i < line.size() && line[i] == ' ' && sp < 4) { i++; sp++; }
	if(sp > 3 || i >= line.size())
		return 0;
	char c = line[i];
	if(c != '=' && c != '-')
		return 0;
	int n = 0;
	for(; i < line.size(); i++) {
		if(line[i] == c) n++;
		else if(line[i] == ' ' || line[i] == '\t') { }
		else return 0;
	}
	if(n == 0)
		return 0;
	return c == '=' ? 1 : 2;
}

static bool stripQuotePrefix(const string& line, string& out) {
	size_t i = 0;
	int sp = 0;
	while(i < line.size() && line[i] == ' ' && sp < 3) { i++; sp++; }
	if(i >= line.size() || line[i] != '>')
		return false;
	i++;
	if(i < line.size() && line[i] == ' ')
		i++;
	out = line.substr(i);
	return true;
}

struct ListMarker {
	bool ok;
	bool ordered;
	char bullet;
	int num;
	int contentIndent;
	string rest;
	ListMarker(): ok(false), ordered(false), bullet(0), num(0), contentIndent(0) {}
};

static ListMarker parseListMarker(const string& line) {
	ListMarker m;
	size_t i = 0;
	int sp = 0;
	while(i < line.size() && line[i] == ' ' && sp <= 3) { i++; sp++; }
	if(i >= line.size())
		return m;
	char c = line[i];
	if(c == '-' || c == '*' || c == '+') {
		i++;
		if(i >= line.size() || (line[i] != ' ' && line[i] != '\t'))
			return m;
		while(i < line.size() && (line[i] == ' ' || line[i] == '\t'))
			i++;
		m.ok = true;
		m.ordered = false;
		m.bullet = c;
		m.contentIndent = (int)i;
		m.rest = line.substr(i);
		return m;
	}
	if(c >= '0' && c <= '9') {
		int n = 0;
		size_t j = i;
		while(j < line.size() && line[j] >= '0' && line[j] <= '9' && n < 100000) {
			n = n * 10 + (line[j] - '0');
			j++;
		}
		if(j >= line.size() || (line[j] != '.' && line[j] != ')'))
			return m;
		j++;
		if(j >= line.size() || (line[j] != ' ' && line[j] != '\t'))
			return m;
		while(j < line.size() && (line[j] == ' ' || line[j] == '\t'))
			j++;
		m.ok = true;
		m.ordered = true;
		m.num = n;
		m.contentIndent = (int)j;
		m.rest = line.substr(j);
		return m;
	}
	return m;
}

static bool parseTableDelim(const string& line, vector<int>& aligns) {
	string t = trim(line);
	if(t.empty())
		return false;
	bool hasDash = false;
	for(size_t k = 0; k < t.size(); k++)
		if(t[k] == '-') hasDash = true;
	if(!hasDash)
		return false;
	aligns.clear();
	string body = t;
	if(!body.empty() && body[0] == '|')
		body = body.substr(1);
	if(!body.empty() && body[body.size() - 1] == '|')
		body = body.substr(0, body.size() - 1);
	size_t i = 0;
	while(i <= body.size()) {
		size_t j = i;
		while(j < body.size() && body[j] != '|')
			j++;
		string cell = trim(body.substr(i, j - i));
		if(cell.empty())
			return false;
		size_t a = 0, b = cell.size();
		bool leftColon = false, rightColon = false;
		if(a < b && cell[a] == ':') { leftColon = true; a++; }
		if(b > a && cell[b - 1] == ':') { rightColon = true; b--; }
		if(b <= a)
			return false;
		for(size_t k = a; k < b; k++)
			if(cell[k] != '-')
				return false;
		int al = -1;
		if(leftColon && rightColon) al = 1;
		else if(leftColon) al = 0;
		else if(rightColon) al = 2;
		aligns.push_back(al);
		if(j >= body.size())
			break;
		i = j + 1;
		if(i > body.size())
			break;
	}
	return !aligns.empty();
}

static vector<string> splitTableRow(const string& line) {
	vector<string> cells;
	string t = trim(line);
	if(!t.empty() && t[0] == '|')
		t = t.substr(1);
	if(!t.empty() && t[t.size() - 1] == '|' && (t.size() < 2 || t[t.size() - 2] != '\\'))
		t = t.substr(0, t.size() - 1);
	string cur;
	for(size_t i = 0; i < t.size(); i++) {
		char c = t[i];
		if(c == '\\' && i + 1 < t.size() && t[i + 1] == '|') {
			cur += '|';
			i++;
			continue;
		}
		if(c == '|') {
			cells.push_back(trim(cur));
			cur.clear();
			continue;
		}
		cur += c;
	}
	cells.push_back(trim(cur));
	return cells;
}

static void parseBlocks(const vector<string>& lines, vector<Block>& arena, vector<int>& out);

static bool isBlockStarter(const string& line) {
	if(isBlank(line))
		return true;
	int lv;
	string htxt;
	if(parseAtxHeading(line, lv, htxt))
		return true;
	char fc; int fl; string info;
	if(isFenceStart(line, fc, fl, info))
		return true;
	if(isThematicBreak(line))
		return true;
	string dummy;
	if(stripQuotePrefix(line, dummy))
		return true;
	ListMarker lm = parseListMarker(line);
	if(lm.ok)
		return true;
	string t = trim(line);
	if(startsWith(t, "$$") || startsWithCI(t, "<svg") || startsWith(t, "\\["))
		return true;
	return false;
}

static void parseBlocks(const vector<string>& lines, vector<Block>& arena, vector<int>& out) {
	size_t i = 0;
	while(i < lines.size()) {
		const string& line = lines[i];
		if(isBlank(line)) {
			i++;
			continue;
		}
		char fc; int flen; string info;
		if(isFenceStart(line, fc, flen, info)) {
			size_t j = i + 1;
			string code;
			bool first = true;
			while(j < lines.size()) {
				if(isFenceClose(lines[j], fc, flen))
					break;
				if(!first)
					code += "\n";
				code += lines[j];
				first = false;
				j++;
			}
			if(j < lines.size())
				j++;
			Block b;
			b.type = Block::Code;
			b.text = code;
			b.lang = firstWord(info);
			string langLow = toLowerStr(b.lang);
			if(langLow == "math" || langLow == "latex" || langLow == "katex" || langLow == "tex") {
				b.type = Block::MathBlock;
				b.lang.clear();
			}
			else if(langLow == "svg") {
				b.type = Block::SvgBlock;
				b.lang.clear();
			}
			out.push_back(addBlock(arena, b));
			i = j;
			continue;
		}
		int lv; string htxt;
		if(parseAtxHeading(line, lv, htxt)) {
			Block b;
			b.type = Block::Heading;
			b.level = lv;
			b.text = htxt;
			parseInline(b.text, 0, b.inlines);
			out.push_back(addBlock(arena, b));
			i++;
			continue;
		}
		if(isThematicBreak(line)) {
			Block b;
			b.type = Block::HR;
			out.push_back(addBlock(arena, b));
			i++;
			continue;
		}
		/* display math */
		string trimmed = trim(line);
		if(startsWith(trimmed, "$$")) {
			string rest = trim(trimmed.substr(2));
			string tex;
			size_t j = i;
			size_t closePos = rest.find("$$");
			if(closePos != string::npos) {
				tex = rest.substr(0, closePos);
				j = i + 1;
			}
			else {
				tex = rest;
				j = i + 1;
				while(j < lines.size()) {
					string t2 = trim(lines[j]);
					if(t2.size() >= 2 && t2.compare(t2.size() - 2, 2, "$$") == 0) {
						string pre = trim(t2.substr(0, t2.size() - 2));
						if(!pre.empty()) {
							if(!tex.empty()) tex += "\n";
							tex += pre;
						}
						j++;
						break;
					}
					if(!tex.empty())
						tex += "\n";
					tex += lines[j];
					j++;
				}
			}
			Block b;
			b.type = Block::MathBlock;
			b.text = tex;
			out.push_back(addBlock(arena, b));
			i = j;
			continue;
		}
		if(startsWith(trimmed, "\\[") && trimmed.find("\\]") != string::npos && trimmed.size() >= 4) {
			string tex = trimmed.substr(2, trimmed.size() - 4);
			Block b;
			b.type = Block::MathBlock;
			b.text = tex;
			out.push_back(addBlock(arena, b));
			i++;
			continue;
		}
		if(startsWith(trimmed, "\\[")) {
			string tex;
			size_t j = i + 1;
			while(j < lines.size()) {
				string t2 = trim(lines[j]);
				size_t e = t2.find("\\]");
				if(e != string::npos) {
					string pre = trim(t2.substr(0, e));
					if(!pre.empty()) {
						if(!tex.empty()) tex += "\n";
						tex += pre;
					}
					j++;
					break;
				}
				if(!tex.empty())
					tex += "\n";
				tex += lines[j];
				j++;
			}
			Block b;
			b.type = Block::MathBlock;
			b.text = tex;
			out.push_back(addBlock(arena, b));
			i = j;
			continue;
		}
		/* raw SVG block */
		if(startsWithCI(trimmed, "<svg")) {
			string svg;
			size_t j = i;
			bool done = false;
			while(j < lines.size()) {
				if(!svg.empty())
					svg += "\n";
				svg += lines[j];
				string low = toLowerStr(lines[j]);
				if(low.find("</svg>") != string::npos) {
					j++;
					done = true;
					break;
				}
				j++;
			}
			if(done) {
				Block b;
				b.type = Block::SvgBlock;
				b.text = svg;
				out.push_back(addBlock(arena, b));
				i = j;
				continue;
			}
		}
		/* block quote */
		string q;
		if(stripQuotePrefix(line, q)) {
			vector<string> sub;
			size_t j = i;
			while(j < lines.size()) {
				string s;
				if(stripQuotePrefix(lines[j], s)) {
					sub.push_back(s);
				}
				else if(isBlank(lines[j])) {
					size_t k = j + 1;
					while(k < lines.size() && isBlank(lines[k]))
						k++;
					string dummy;
					if(k < lines.size() && stripQuotePrefix(lines[k], dummy))
						sub.push_back("");
					else
						break;
				}
				else {
					break;
				}
				j++;
			}
			Block b;
			b.type = Block::Quote;
			parseBlocks(sub, arena, b.children);
			out.push_back(addBlock(arena, b));
			i = j;
			continue;
		}
		/* table */
		if(line.find('|') != string::npos && i + 1 < lines.size()) {
			vector<int> aligns;
			if(parseTableDelim(lines[i + 1], aligns)) {
				Block b;
				b.type = Block::Table;
				b.rows.push_back(splitTableRow(line));
				b.aligns = aligns;
				size_t ncols = b.rows[0].size();
				size_t j = i + 2;
				while(j < lines.size()) {
					if(isBlank(lines[j]))
						break;
					if(lines[j].find('|') == string::npos)
						break;
					vector<string> cells = splitTableRow(lines[j]);
					while(cells.size() < ncols)
						cells.push_back("");
					if(cells.size() > ncols)
						cells.resize(ncols);
					b.rows.push_back(cells);
					j++;
				}
				out.push_back(addBlock(arena, b));
				i = j;
				continue;
			}
		}
		/* list */
		ListMarker lm = parseListMarker(line);
		if(lm.ok) {
			Block list;
			list.type = Block::List;
			list.ordered = lm.ordered;
			list.startNum = lm.ordered ? lm.num : 1;
			size_t j = i;
			while(j < lines.size()) {
				ListMarker m = parseListMarker(lines[j]);
				if(!m.ok || m.ordered != lm.ordered || (!m.ordered && m.bullet != lm.bullet))
					break;
				vector<string> sub;
				string first = m.rest;
				int contentIndent = m.contentIndent;
				bool task = false;
				bool checked = false;
				if(first.size() >= 3 && first[0] == '[' && first[2] == ']' &&
						(first[1] == ' ' || first[1] == 'x' || first[1] == 'X') &&
						(first.size() == 3 || first[3] == ' ')) {
					task = true;
					checked = (first[1] == 'x' || first[1] == 'X');
					first = first.size() > 4 ? first.substr(4) : "";
					first = trimLeft(first);
				}
				sub.push_back(first);
				j++;
				while(j < lines.size()) {
					if(isBlank(lines[j])) {
						size_t k = j + 1;
						while(k < lines.size() && isBlank(lines[k]))
							k++;
						if(k < lines.size()) {
							string nxt = stripIndent(lines[k], contentIndent);
							ListMarker nm = parseListMarker(nxt);
							bool indented = leadingSpaces(lines[k]) >= contentIndent;
							if(indented || nm.ok) {
								sub.push_back("");
								j++;
								continue;
							}
						}
						break;
					}
					ListMarker nm = parseListMarker(lines[j]);
					if(nm.ok && nm.ordered == lm.ordered &&
							(lm.ordered || nm.bullet == lm.bullet) && leadingSpaces(lines[j]) <= 3)
						break;
					if(leadingSpaces(lines[j]) == 0 && !nm.ok && isBlockStarter(lines[j]))
						break;
					sub.push_back(stripIndent(lines[j], contentIndent));
					j++;
				}
				Block item;
				item.type = Block::ListItem;
				item.ordered = lm.ordered;
				item.task = task;
				item.taskChecked = checked;
				while(!sub.empty() && isBlank(sub.back()))
					sub.pop_back();
				parseBlocks(sub, arena, item.children);
				list.children.push_back(addBlock(arena, item));
				size_t k = j;
				while(k < lines.size() && isBlank(lines[k]))
					k++;
				if(k < lines.size()) {
					ListMarker nm = parseListMarker(lines[k]);
					if(nm.ok && nm.ordered == lm.ordered &&
							(lm.ordered || nm.bullet == lm.bullet) && leadingSpaces(lines[k]) <= 3) {
						j = k;
						continue;
					}
				}
				break;
			}
			out.push_back(addBlock(arena, list));
			i = j;
			continue;
		}
		/* paragraph (possibly setext heading) */
		string para = line;
		size_t j = i + 1;
		int setext = 0;
		while(j < lines.size()) {
			if(isBlank(lines[j]))
				break;
			int sl = setextLevel(lines[j]);
			if(sl > 0 && !para.empty()) {
				setext = sl;
				j++;
				break;
			}
			char fc2; int fl2; string info2;
			if(isFenceStart(lines[j], fc2, fl2, info2))
				break;
			ListMarker m2 = parseListMarker(lines[j]);
			if(m2.ok)
				break;
			string dummy;
			if(stripQuotePrefix(lines[j], dummy))
				break;
			if(isThematicBreak(lines[j]))
				break;
			string t2 = trim(lines[j]);
			if(startsWith(t2, "$$") || startsWithCI(t2, "<svg") || startsWith(t2, "\\["))
				break;
			para += "\n";
			para += lines[j];
			j++;
		}
		Block b;
		if(setext > 0) {
			b.type = Block::Heading;
			b.level = setext;
			b.text = trim(para);
			parseInline(b.text, 0, b.inlines);
		}
		else {
			b.type = Block::Paragraph;
			b.text = para;
			parseInline(para, 0, b.inlines);
		}
		out.push_back(addBlock(arena, b));
		i = j;
	}
}

/* ------------------------------------------------------------------ */
/* Draw item model                                                     */
/* ------------------------------------------------------------------ */
struct LineBox {
	bool object;
	string text;
	uint8_t flags;
	uint32_t color;
	uint32_t bg;
	int x;
	int w;
	int fontSize;
	int objKind;   /* 0 text, 1 math, 2 image */
	shared_ptr<MarkdownMath::Box> math;
	graph_t* image;
	bool ownsImage;
	int objAscent;
	int objDescent;
	LineBox(): object(false), flags(0), color(0), bg(0), x(0), w(0), fontSize(0),
		objKind(0), image(NULL), ownsImage(false), objAscent(0), objDescent(0) {}
};

struct Item {
	enum Kind { Line, Rect, Frame, Code, Image, Math, HLine, Check, TableBG } kind;
	int x, y, w, h;
	uint32_t color;
	int radius;
	int thickness;
	vector<LineBox> boxes;
	int lineAscent;
	vector<string> codeLines;
	string label;
	int fontSize;
	graph_t* image;
	bool ownsImage;
	shared_ptr<MarkdownMath::Box> math;
	bool checked;
	vector<int> tableY;
	vector<int> tableH;
	Item(): kind(Rect), x(0), y(0), w(0), h(0), color(0), radius(0), thickness(1),
		lineAscent(0), fontSize(0), image(NULL), ownsImage(false), checked(false) {}
};

struct FlowTok {
	bool object;
	string text;
	uint8_t flags;
	uint32_t color;
	uint32_t bg;
	int fontSize;
	int w;
	int objKind;
	shared_ptr<MarkdownMath::Box> math;
	graph_t* image;
	bool ownsImage;
	int objAsc;
	int objDesc;
	bool isSpace;
	bool hardBreak;
	FlowTok(): object(false), flags(0), color(0), bg(0), fontSize(0), w(0), objKind(0),
		image(NULL), ownsImage(false), objAsc(0), objDesc(0), isSpace(false), hardBreak(false) {}
};

/* ------------------------------------------------------------------ */
/* Markdown implementation                                             */
/* ------------------------------------------------------------------ */
struct Markdown::Impl {
	vector<Block> blocks;
	vector<int> roots;
	vector<Item> items;
	int contentHeight;
	int layoutWidth;
	int viewportH;
	int scrollY;
	bool layoutDirty;
	int cursorY;
	int baseSize;
	uint32_t bodyColor;
	font_t* fontBody;
	font_t* fontMono;
	map<string, graph_t*> imageCache;
	bool noTopGap;
	int listDepth;
	font_t* tableMono;
	string basePath;
	/* scrollbar drag state */
	bool barDrag;
	bool contentDrag;
	int barGrab;
	int dragStartY;
	int dragStartScroll;

	Impl(): contentHeight(0), layoutWidth(-1), viewportH(0), scrollY(0),
		layoutDirty(true), cursorY(0), baseSize(15), bodyColor(0xff1e293b),
		fontBody(NULL), fontMono(NULL), noTopGap(false), listDepth(0),
		tableMono(NULL), barDrag(false), contentDrag(false), barGrab(0),
		dragStartY(0), dragStartScroll(0) {}

	~Impl() {
		clearItems();
		for(map<string, graph_t*>::iterator it = imageCache.begin(); it != imageCache.end(); ++it)
			if(it->second != NULL)
				graph_free(it->second);
		if(fontBody != NULL)
			font_free(fontBody);
		if(fontMono != NULL && fontMono != fontBody)
			font_free(fontMono);
	}

	void ensureFonts() {
		if(fontBody == NULL) {
			fontBody = font_new("system-cn", true);
			if(fontBody == NULL)
				fontBody = font_new("system", true);
		}
		if(fontMono == NULL) {
			fontMono = font_new("Hack-Regular", true);
			if(fontMono == NULL)
				fontMono = font_new("Menlo", true);
			if(fontMono == NULL)
				fontMono = fontBody;
		}
	}

	void clearItems() {
		for(size_t i = 0; i < items.size(); i++) {
			Item& it = items[i];
			if(it.kind == Item::Line) {
				for(size_t k = 0; k < it.boxes.size(); k++)
					if(it.boxes[k].object && it.boxes[k].ownsImage && it.boxes[k].image != NULL)
						graph_free(it.boxes[k].image);
			}
			if(it.kind == Item::Image && it.ownsImage && it.image != NULL)
				graph_free(it.image);
		}
		items.clear();
	}

	graph_t* loadImage(const string& src) {
		map<string, graph_t*>::iterator it = imageCache.find(src);
		if(it != imageCache.end())
			return it->second;
		graph_t* img = NULL;
		if(!src.empty()) {
			if(src[0] == '/') {
				img = graph_image_new(src.c_str());
			}
			else {
				if(!basePath.empty()) {
					string cand = basePath + "/" + src;
					img = graph_image_new(cand.c_str());
				}
				if(img == NULL)
					img = graph_image_new(src.c_str());
				if(img == NULL) {
					string res = X::getResFullName(src.c_str());
					if(!res.empty())
						img = graph_image_new(res.c_str());
				}
			}
		}
		imageCache[src] = img;
		return img;
	}

	void addGap(int n) {
		if(n <= 0)
			return;
		if(noTopGap) {
			noTopGap = false;
			return;
		}
		cursorY += n;
	}

	int textWidth(const string& text, font_t* ft, int fontSize) {
		int w = 0;
		size_t i = 0;
		while(i < text.size()) {
			uint32_t cp = 0;
			int len = decodeUtf8(text, i, cp);
			if(len <= 0)
				break;
			uint32_t cw = 0;
			font_char_size(cp, ft, (uint32_t)fontSize, &cw, NULL);
			w += (int)cw;
			i += (size_t)len;
		}
		return w;
	}

	void addSimpleLine(const string& text, int x, int y, int fontSize,
			uint32_t color, uint8_t flags) {
		LineBox b;
		b.text = text;
		b.flags = flags;
		b.color = color;
		b.fontSize = fontSize;
		font_t* ft = (flags & F_CODE) ? fontMono : fontBody;
		b.w = textWidth(text, ft, fontSize);
		b.x = 0;
		MarkdownMath::Metrics m = MarkdownMath::fontMetrics(ft, fontSize);
		Item it;
		it.kind = Item::Line;
		it.x = x;
		it.y = y;
		it.w = b.w + 4;
		it.h = m.height + 2;
		it.lineAscent = m.ascent;
		it.boxes.push_back(b);
		items.push_back(it);
	}

	/* ---- inline flow tokens ---- */
	void pushTextToken(vector<FlowTok>& toks, const string& text, uint8_t flags,
			uint32_t color, uint32_t bg, int fontSize, font_t* ft) {
		FlowTok t;
		t.text = text;
		t.flags = flags;
		t.color = color;
		t.bg = bg;
		t.fontSize = fontSize;
		t.w = textWidth(text, ft, fontSize);
		toks.push_back(t);
	}

	void tokenizeText(const string& text, uint8_t flags, uint32_t color, uint32_t bg,
			int fontSize, font_t* ft, vector<FlowTok>& toks) {
		string word;
		size_t i = 0;
		while(i < text.size()) {
			uint32_t cp = 0;
			int len = decodeUtf8(text, i, cp);
			if(len <= 0)
				break;
			if(cp == ' ' || cp == '\t' || cp == 0x3000) {
				if(!word.empty()) {
					pushTextToken(toks, word, flags, color, bg, fontSize, ft);
					word.clear();
				}
				FlowTok t;
				t.isSpace = true;
				t.text = " ";
				t.flags = flags;
				t.color = color;
				t.bg = bg;
				t.fontSize = fontSize;
				t.w = textWidth(" ", ft, fontSize);
				toks.push_back(t);
				i += (size_t)len;
				continue;
			}
			bool cjk = (cp >= 0x2E80 && cp <= 0x9FFF) || (cp >= 0xF900 && cp <= 0xFAFF) ||
					(cp >= 0x3000 && cp <= 0x303F) || (cp >= 0xFF00 && cp <= 0xFFEF);
			if(cjk) {
				if(!word.empty()) {
					pushTextToken(toks, word, flags, color, bg, fontSize, ft);
					word.clear();
				}
				pushTextToken(toks, text.substr(i, (size_t)len), flags, color, bg, fontSize, ft);
				i += (size_t)len;
				continue;
			}
			word += text.substr(i, (size_t)len);
			i += (size_t)len;
		}
		if(!word.empty())
			pushTextToken(toks, word, flags, color, bg, fontSize, ft);
	}

	graph_t* loadInlineImage(const string& src, int maxW, int& outW, int& outH) {
		graph_t* img = loadImage(src);
		outW = 0;
		outH = 0;
		if(img == NULL)
			return NULL;
		int dw = img->w, dh = img->h;
		if(dw > maxW && dw > 0) {
			dh = dh * maxW / dw;
			dw = maxW;
		}
		if(dw < 1) dw = 1;
		if(dh < 1) dh = 1;
		outW = dw;
		outH = dh;
		return img;
	}

	void buildFlow(const vector<Inline>& inlines, uint32_t color, int fontSize,
			int maxW, vector<FlowTok>& toks) {
		int monoSize = fontSize - 1;
		if(monoSize < 10)
			monoSize = 10;
		for(size_t k = 0; k < inlines.size(); k++) {
			const Inline& in = inlines[k];
			if(in.type == Inline::Text) {
				uint32_t c = color;
				uint32_t bg = 0;
				int fs = fontSize;
				font_t* ft = fontBody;
				if(in.flags & F_LINK)
					c = COL_LINK;
				if(in.flags & F_CODE) {
					c = COL_INLINE_CODE_FG;
					bg = COL_INLINE_CODE_BG;
					fs = monoSize;
					ft = fontMono;
				}
				tokenizeText(in.text, in.flags, c, bg, fs, ft, toks);
			}
			else if(in.type == Inline::Math) {
				FlowTok t;
				t.object = true;
				t.objKind = 1;
				int ms = in.displayMath ? (fontSize + 2) : (fontSize + 1);
				t.math = MarkdownMath::parse(in.text, ms, in.displayMath, fontBody);
				if(t.math != NULL) {
					t.w = t.math->width;
					t.objAsc = t.math->ascent;
					t.objDesc = t.math->descent;
					t.color = COL_HEADING;
					toks.push_back(t);
				}
			}
			else if(in.type == Inline::Image) {
				int dw = 0, dh = 0;
				graph_t* img = loadInlineImage(in.src, maxW, dw, dh);
				if(img != NULL) {
					FlowTok t;
					t.object = true;
					t.objKind = 2;
					t.image = img;
					t.w = dw;
					t.objAsc = dh;
					t.objDesc = 0;
					t.color = color;
					toks.push_back(t);
				}
				else {
					string alt = in.text.empty() ? string("[image]") : ("[" + in.text + "]");
					tokenizeText(alt, in.flags | F_ITALIC, COL_MUTED, 0, fontSize, fontBody, toks);
				}
			}
			else if(in.type == Inline::Svg) {
				graph_t* img = graph_image_new_from_data(GRAPH_IMAGE_TYPE_SVG,
						(const uint8_t*)in.text.data(), (uint32_t)in.text.size());
				if(img != NULL) {
					int dw = img->w, dh = img->h;
					if(dw > maxW && dw > 0) {
						dh = dh * maxW / dw;
						dw = maxW;
					}
					if(dw < 1) dw = 1;
					if(dh < 1) dh = 1;
					FlowTok t;
					t.object = true;
					t.objKind = 2;
					t.image = img;
					t.ownsImage = true;
					t.w = dw;
					t.objAsc = dh;
					t.objDesc = 0;
					toks.push_back(t);
				}
			}
			else if(in.type == Inline::Break) {
				FlowTok t;
				t.hardBreak = true;
				toks.push_back(t);
			}
		}
	}

	void layoutInlines(const vector<Inline>& inlines, int left, int width,
			uint32_t color, int fontSize, int align) {
		vector<FlowTok> toks;
		buildFlow(inlines, color, fontSize, width, toks);
		if(toks.empty())
			return;
		vector<LineBox> line;
		int curX = 0;
		int lineAsc = 0;
		int lineDesc = 0;

		auto flushLine = [&]() {
			while(!line.empty() && !line.back().object && trim(line.back().text).empty())
				line.pop_back();
			if(line.empty()) {
				curX = 0;
				lineAsc = 0;
				lineDesc = 0;
				return;
			}
			int lw = 0;
			for(size_t b = 0; b < line.size(); b++) {
				int e = line[b].x + line[b].w;
				if(e > lw) lw = e;
			}
			int shift = 0;
			if(align == 1)
				shift = (width - lw) / 2;
			else if(align == 2)
				shift = width - lw;
			for(size_t b = 0; b < line.size(); b++)
				line[b].x += shift;
			Item it;
			it.kind = Item::Line;
			it.x = left;
			it.y = cursorY;
			it.w = width;
			it.h = lineAsc + lineDesc + 3;
			it.lineAscent = lineAsc;
			it.boxes = line;
			items.push_back(it);
			cursorY += it.h;
			line.clear();
			curX = 0;
			lineAsc = 0;
			lineDesc = 0;
		};

		for(size_t ti = 0; ti < toks.size(); ti++) {
			FlowTok& t = toks[ti];
			if(t.hardBreak) {
				flushLine();
				continue;
			}
			if(t.object) {
				if(!line.empty() && curX + t.w > width)
					flushLine();
				LineBox lb;
				lb.object = true;
				lb.objKind = t.objKind;
				lb.math = t.math;
				lb.image = t.image;
				lb.ownsImage = t.ownsImage;
				lb.w = t.w;
				lb.x = curX;
				lb.objAscent = t.objAsc;
				lb.objDescent = t.objDesc;
				lb.color = t.color;
				lb.fontSize = t.fontSize;
				line.push_back(lb);
				curX += t.w;
				if(t.objAsc > lineAsc) lineAsc = t.objAsc;
				if(t.objDesc > lineDesc) lineDesc = t.objDesc;
				continue;
			}
			if(t.isSpace) {
				if(line.empty())
					continue;
				if(curX + t.w > width) {
					flushLine();
					continue;
				}
				if(!line.empty() && !line.back().object && line.back().flags == t.flags &&
						line.back().color == t.color && line.back().bg == t.bg &&
						line.back().fontSize == t.fontSize) {
					line.back().text += t.text;
					line.back().w += t.w;
				}
				else {
					LineBox lb;
					lb.text = t.text;
					lb.flags = t.flags;
					lb.color = t.color;
					lb.bg = t.bg;
					lb.fontSize = t.fontSize;
					lb.x = curX;
					lb.w = t.w;
					line.push_back(lb);
				}
				curX += t.w;
				font_t* ft = (t.flags & F_CODE) ? fontMono : fontBody;
				MarkdownMath::Metrics m = MarkdownMath::fontMetrics(ft, t.fontSize);
				if(m.ascent > lineAsc) lineAsc = m.ascent;
				if(m.descent > lineDesc) lineDesc = m.descent;
				continue;
			}
			font_t* ft = (t.flags & F_CODE) ? fontMono : fontBody;
			if(!line.empty() && curX + t.w > width)
				flushLine();
			if(t.w > width && curX == 0) {
				string restText = t.text;
				size_t pos = 0;
				while(pos < restText.size()) {
					uint32_t cp = 0;
					int len = decodeUtf8(restText, pos, cp);
					if(len <= 0)
						break;
					uint32_t cw = 0;
					font_char_size(cp, ft, (uint32_t)t.fontSize, &cw, NULL);
					if(!line.empty() && curX + (int)cw > width)
						flushLine();
					string part = restText.substr(pos, (size_t)len);
					if(!line.empty() && !line.back().object && line.back().flags == t.flags &&
							line.back().color == t.color && line.back().bg == t.bg &&
							line.back().fontSize == t.fontSize) {
						line.back().text += part;
						line.back().w += (int)cw;
					}
					else {
						LineBox lb;
						lb.text = part;
						lb.flags = t.flags;
						lb.color = t.color;
						lb.bg = t.bg;
						lb.fontSize = t.fontSize;
						lb.x = curX;
						lb.w = (int)cw;
						line.push_back(lb);
					}
					curX += (int)cw;
					MarkdownMath::Metrics m = MarkdownMath::fontMetrics(ft, t.fontSize);
					if(m.ascent > lineAsc) lineAsc = m.ascent;
					if(m.descent > lineDesc) lineDesc = m.descent;
					pos += (size_t)len;
				}
				continue;
			}
			if(!line.empty() && !line.back().object && line.back().flags == t.flags &&
					line.back().color == t.color && line.back().bg == t.bg &&
					line.back().fontSize == t.fontSize) {
				line.back().text += t.text;
				line.back().w += t.w;
			}
			else {
				LineBox lb;
				lb.text = t.text;
				lb.flags = t.flags;
				lb.color = t.color;
				lb.bg = t.bg;
				lb.fontSize = t.fontSize;
				lb.x = curX;
				lb.w = t.w;
				line.push_back(lb);
			}
			curX += t.w;
			MarkdownMath::Metrics m = MarkdownMath::fontMetrics(ft, t.fontSize);
			if(m.ascent > lineAsc) lineAsc = m.ascent;
			if(m.descent > lineDesc) lineDesc = m.descent;
		}
		flushLine();
	}

	int naturalWidth(const vector<Inline>& inlines, int fontSize) {
		int w = 0;
		int monoSize = fontSize - 1;
		if(monoSize < 10)
			monoSize = 10;
		for(size_t k = 0; k < inlines.size(); k++) {
			const Inline& in = inlines[k];
			if(in.type == Inline::Text) {
				font_t* ft = fontBody;
				int fs = fontSize;
				if(in.flags & F_CODE) { ft = fontMono; fs = monoSize; }
				w += textWidth(in.text, ft, fs);
			}
			else if(in.type == Inline::Math) {
				shared_ptr<MarkdownMath::Box> box =
						MarkdownMath::parse(in.text, fontSize + 1, false, fontBody);
				if(box != NULL)
					w += box->width;
			}
			else if(in.type == Inline::Image)
				w += 60;
			else if(in.type == Inline::Break)
				w += fontSize;
		}
		return w;
	}

	/* ---- block layout ---- */
	void layoutImageLike(const string& src, const string& alt, int left, int width,
			bool svgMem, const string& svgData) {
		addGap(10);
		graph_t* img = NULL;
		if(svgMem) {
			img = graph_image_new_from_data(GRAPH_IMAGE_TYPE_SVG,
					(const uint8_t*)svgData.data(), (uint32_t)svgData.size());
		}
		else {
			img = loadImage(src);
		}
		if(img == NULL) {
			Item ph;
			ph.kind = Item::Rect;
			ph.x = left;
			ph.y = cursorY;
			ph.w = width;
			ph.h = 42;
			ph.color = COL_PLACEHOLDER_BG;
			ph.radius = 8;
			items.push_back(ph);
			int h = 42;
			if(!alt.empty()) {
				int save = cursorY;
				cursorY = save + 12;
				vector<Inline> tmp;
				addTextInline(tmp, F_ITALIC, alt);
				layoutInlines(tmp, left, width, COL_MUTED, baseSize - 1, 1);
				h = cursorY - save + 12;
				cursorY = save;
			}
			cursorY += h;
			return;
		}
		int dw = img->w, dh = img->h;
		if(dw > width && dw > 0) {
			dh = dh * width / dw;
			dw = width;
		}
		if(dw < 1) dw = 1;
		if(dh < 1) dh = 1;
		Item it;
		it.kind = Item::Image;
		it.x = left + (width - dw) / 2;
		it.y = cursorY;
		it.w = dw;
		it.h = dh;
		it.image = img;
		it.ownsImage = svgMem;
		items.push_back(it);
		cursorY += dh;
	}

	void layoutList(const Block& list, int left, int width, uint32_t color) {
		addGap(6);
		int indentW = 22;
		int number = list.ordered ? list.startNum : 1;
		for(size_t k = 0; k < list.children.size(); k++) {
			const Block& item = blocks[(size_t)list.children[k]];
			int itemLeft = left + indentW;
			int itemW = width - indentW;
			if(itemW < 20)
				itemW = 20;
			int startY = cursorY;
			size_t firstIdx = items.size();
			bool savedNoTop = noTopGap;
			noTopGap = true;
			int depth = listDepth;
			listDepth = depth + 1;
			for(size_t c = 0; c < item.children.size(); c++)
				layoutBlock(item.children[c], itemLeft, itemW, color);
			listDepth = depth;
			noTopGap = savedNoTop;
			int baseline = startY + baseSize;
			for(size_t q = firstIdx; q < items.size(); q++) {
				if(items[q].kind == Item::Line) {
					baseline = items[q].y + items[q].lineAscent;
					break;
				}
				if(items[q].kind == Item::Code || items[q].kind == Item::Image ||
						items[q].kind == Item::Math) {
					baseline = items[q].y + baseSize;
					break;
				}
			}
			MarkdownMath::Metrics m = MarkdownMath::fontMetrics(fontBody, baseSize);
			if(item.task) {
				Item chk;
				chk.kind = Item::Check;
				chk.x = left + 1;
				chk.y = baseline - baseSize * 3 / 4 - 1;
				chk.w = 13;
				chk.h = 13;
				chk.checked = item.taskChecked;
				chk.color = COL_CHECK_BORDER;
				items.push_back(chk);
			}
			else if(list.ordered) {
				char buf[24];
				snprintf(buf, sizeof(buf), "%d.", number);
				string txt = buf;
				int tw = textWidth(txt, fontBody, baseSize);
				int mx = left + indentW - 10 - tw;
				if(mx < left + 1)
					mx = left + 1;
				addSimpleLine(txt, mx, baseline - m.ascent, baseSize, COL_MUTED, 0);
			}
			else {
				static const uint32_t bullets[3] = { 0x2022, 0x2013, 0x00B7 };
				string btxt = MarkdownMath::utf8Encode(bullets[(unsigned)depth % 3]);
				int bw = textWidth(btxt, fontBody, baseSize);
				int mx = left + (indentW - 4 - bw) / 2;
				if(mx < left + 1)
					mx = left + 1;
				addSimpleLine(btxt, mx, baseline - m.ascent, baseSize, COL_ACCENT, 0);
			}
			number++;
			cursorY += 4;
		}
	}

	void layoutTable(const Block& b, int left, int width, uint32_t color) {
		addGap(10);
		if(b.rows.empty())
			return;
		int nrows = (int)b.rows.size();
		int ncols = (int)b.rows[0].size();
		if(ncols <= 0)
			return;
		int padX = 10;
		int padY = 8;
		int cellFont = baseSize - 1;
		if(cellFont < 10)
			cellFont = 10;
		vector<int> natural((size_t)ncols, 0);
		vector<int> minW((size_t)ncols, 0);
		vector<vector<Inline> > cellInlines;
		cellInlines.resize((size_t)nrows * (size_t)ncols);
		for(int r = 0; r < nrows; r++) {
			for(int c = 0; c < ncols; c++) {
				vector<Inline>& ci = cellInlines[(size_t)r * (size_t)ncols + (size_t)c];
				parseInline(b.rows[r][c], r == 0 ? F_BOLD : 0, ci);
				int nw = naturalWidth(ci, cellFont);
				if(nw > natural[c]) natural[c] = nw;
			}
		}
		for(int c = 0; c < ncols; c++) {
			minW[c] = 40;
			natural[c] += padX * 2;
			if(natural[c] < minW[c]) natural[c] = minW[c];
		}
		int total = 0;
		for(int c = 0; c < ncols; c++)
			total += natural[c];
		vector<int> colW = natural;
		if(total > width) {
			int sumMin = 0;
			for(int c = 0; c < ncols; c++)
				sumMin += minW[c];
			if(sumMin >= width) {
				for(int c = 0; c < ncols; c++)
					colW[c] = width * minW[c] / sumMin;
			}
			else {
				int remain = width - sumMin;
				int sumExtra = 0;
				for(int c = 0; c < ncols; c++)
					sumExtra += natural[c] - minW[c];
				for(int c = 0; c < ncols; c++) {
					int extra = sumExtra > 0 ? (int)((long long)remain * (natural[c] - minW[c]) / sumExtra) : 0;
					colW[c] = minW[c] + extra;
				}
			}
		}
		int tableTop = cursorY;
		size_t tableStart = items.size();
		vector<int> rowsY;
		vector<int> rowsH;
		for(int r = 0; r < nrows; r++) {
			int rTop = cursorY;
			int rowH = baseSize + padY * 2;
			size_t mark = items.size();
			int cx = left;
			for(int c = 0; c < ncols; c++) {
				int cellX = cx + padX;
				int cellW = colW[c] - padX * 2;
				if(cellW < 10) cellW = 10;
				int saveCursor = cursorY;
				cursorY = 0;
				int al = c < (int)b.aligns.size() ? b.aligns[c] : -1;
				int alignArg = al == 1 ? 1 : (al == 2 ? 2 : 0);
				layoutInlines(cellInlines[(size_t)r * (size_t)ncols + (size_t)c],
						cellX, cellW, color, cellFont, alignArg);
				int used = cursorY;
				cursorY = saveCursor;
				if(used + padY * 2 > rowH)
					rowH = used + padY * 2;
				cx += colW[c];
			}
			for(size_t q = mark; q < items.size(); q++)
				items[q].y += rTop + padY;
			rowsY.push_back(rTop);
			rowsH.push_back(rowH);
			cursorY = rTop + rowH;
		}
		int tableH = cursorY - tableTop;
		Item bg;
		bg.kind = Item::TableBG;
		bg.x = left;
		bg.y = tableTop;
		bg.w = width;
		bg.h = tableH;
		bg.tableY = rowsY;
		bg.tableH = rowsH;
		items.insert(items.begin() + (long)tableStart, bg);
	}

	void layoutBlock(int id, int left, int width, uint32_t color) {
		const Block& b = blocks[(size_t)id];
		switch(b.type) {
		case Block::Paragraph: {
			addGap(10);
			if(b.inlines.size() == 1 && b.inlines[0].type == Inline::Image) {
				layoutImageLike(b.inlines[0].src, b.inlines[0].text, left, width, false, "");
				break;
			}
			if(b.inlines.size() == 1 && b.inlines[0].type == Inline::Math && b.inlines[0].displayMath) {
				addGap(4);
				shared_ptr<MarkdownMath::Box> box =
						MarkdownMath::parse(b.inlines[0].text, baseSize + 5, true, fontBody);
				if(box != NULL) {
					Item it;
					it.kind = Item::Math;
					it.x = left;
					it.y = cursorY;
					it.w = width;
					it.h = box->height();
					it.math = box;
					items.push_back(it);
					cursorY += it.h + 4;
				}
				break;
			}
			layoutInlines(b.inlines, left, width, color, baseSize, 0);
			break;
		}
		case Block::Heading: {
			static const int extra[6] = { 15, 10, 6, 3, 1, 0 };
			int lv = b.level;
			if(lv < 1) lv = 1;
			if(lv > 6) lv = 6;
			int fsize = baseSize + extra[lv - 1];
			addGap(fsize + 6);
			layoutInlines(b.inlines, left, width, COL_HEADING, fsize, 0);
			if(lv <= 2) {
				Item hr;
				hr.kind = Item::HLine;
				hr.x = left;
				hr.y = cursorY + 1;
				hr.w = width;
				hr.h = 1;
				hr.color = COL_HR;
				items.push_back(hr);
				cursorY += 4;
			}
			break;
		}
		case Block::Code: {
			addGap(10);
			int monoSize = baseSize - 2;
			if(monoSize < 10)
				monoSize = 10;
			int pad = 12;
			int lineH = monoSize + 7;
			int headerH = b.lang.empty() ? 0 : 20;
			vector<string> lines = splitLines(b.text);
			if(!lines.empty() && lines.back().empty())
				lines.pop_back();
			int blockH = pad * 2 + headerH + (int)lines.size() * lineH;
			Item it;
			it.kind = Item::Code;
			it.x = left;
			it.y = cursorY;
			it.w = width;
			it.h = blockH;
			it.color = COL_CODE_BG;
			it.codeLines = lines;
			it.label = b.lang;
			it.fontSize = monoSize;
			it.radius = 10;
			items.push_back(it);
			cursorY += blockH;
			break;
		}
		case Block::Quote: {
			addGap(10);
			int shift = 14;
			int startY = cursorY;
			bool savedNoTop = noTopGap;
			noTopGap = true;
			for(size_t c = 0; c < b.children.size(); c++)
				layoutBlock(b.children[c], left + shift, width - shift, COL_QUOTE_TEXT);
			noTopGap = savedNoTop;
			int endY = cursorY;
			Item bar;
			bar.kind = Item::Rect;
			bar.x = left + 1;
			bar.y = startY + 1;
			bar.w = 4;
			bar.h = endY - startY - 2;
			if(bar.h < 4) bar.h = 4;
			bar.color = COL_QUOTE_BAR;
			bar.radius = 2;
			items.push_back(bar);
			break;
		}
		case Block::List:
			layoutList(b, left, width, color);
			break;
		case Block::ListItem:
			addGap(6);
			for(size_t c = 0; c < b.children.size(); c++)
				layoutBlock(b.children[c], left, width, color);
			break;
		case Block::HR: {
			addGap(14);
			Item hr;
			hr.kind = Item::HLine;
			hr.x = left;
			hr.y = cursorY;
			hr.w = width;
			hr.h = 1;
			hr.color = COL_HR;
			items.push_back(hr);
			cursorY += 14;
			break;
		}
		case Block::MathBlock: {
			addGap(12);
			shared_ptr<MarkdownMath::Box> box =
					MarkdownMath::parse(b.text, baseSize + 5, true, fontBody);
			if(box != NULL) {
				Item it;
				it.kind = Item::Math;
				it.x = left;
				it.y = cursorY;
				it.w = width;
				it.h = box->height();
				it.math = box;
				items.push_back(it);
				cursorY += it.h + 6;
			}
			break;
		}
		case Block::SvgBlock:
			layoutImageLike("", "", left, width, true, b.text);
			break;
		case Block::Table:
			layoutTable(b, left, width, color);
			break;
		}
	}

	void layout(int width) {
		ensureFonts();
		clearItems();
		cursorY = 4;
		noTopGap = false;
		listDepth = 0;
		for(size_t i = 0; i < roots.size(); i++)
			layoutBlock(roots[i], 0, width, bodyColor);
		contentHeight = cursorY + 4;
		layoutWidth = width;
		layoutDirty = false;
	}

	/* ---- drawing ---- */
	void drawLineItem(graph_t* g, const Item& it, int ox, int iy) {
		int baseY = iy + it.lineAscent;
		for(size_t bi = 0; bi < it.boxes.size(); bi++) {
			const LineBox& box = it.boxes[bi];
			int bx = ox + it.x + box.x;
			if(!box.object) {
				font_t* ft = (box.flags & F_CODE) ? fontMono : fontBody;
				MarkdownMath::Metrics m = MarkdownMath::fontMetrics(ft, box.fontSize);
				if(box.bg != 0)
					ControlUtil::fillRound(g, bx - 3, baseY - m.ascent - 1,
							box.w + 6, m.ascent + m.descent + 2, 4, box.bg);
				int topY = baseY - m.ascent;
				int penX = bx;
				const char* p = box.text.c_str();
				while(*p != 0) {
					uint32_t cp = 0;
					int len = MarkdownMath::utf8Decode(p, cp);
					if(len <= 0)
						break;
					uint32_t adv = 0;
					graph_draw_unicode_font_ex(g, penX, topY, cp, ft,
							(uint32_t)box.fontSize, box.color,
							(box.flags & F_BOLD) ? 1 : 0,
							(box.flags & F_ITALIC) ? 1 : 0, &adv, NULL);
					penX += (int)adv;
					p += len;
				}
				if(box.flags & F_STRIKE)
					graph_fill_rect(g, bx, baseY - box.fontSize * 32 / 100,
							box.w, box.fontSize / 12 > 0 ? box.fontSize / 12 : 1, box.color);
				if(box.flags & F_LINK)
					graph_fill_rect(g, bx, baseY + 2, box.w, 1, box.color);
			}
			else if(box.objKind == 1 && box.math) {
				MarkdownMath::draw(g, box.math.get(), bx, baseY, box.color, fontBody);
			}
			else if(box.objKind == 2 && box.image) {
				int bh = box.objAscent + box.objDescent;
				graph_blt_alpha(box.image, 0, 0, box.image->w, box.image->h,
						g, bx, baseY - box.objAscent, box.w, bh, 0xff);
			}
		}
	}

	void drawContent(graph_t* g, int ox, int oy) {
		int top = scrollY;
		int bottom = scrollY + viewportH;
		for(size_t i = 0; i < items.size(); i++) {
			Item& it = items[i];
			if(it.y + it.h < top - 2 || it.y > bottom + 2)
				continue;
			int iy = oy + it.y - scrollY;
			int ix = ox + it.x;
			switch(it.kind) {
			case Item::Line:
				drawLineItem(g, it, ox, iy);
				break;
			case Item::Rect:
				if(it.radius > 1)
					ControlUtil::fillRound(g, ix, iy, it.w, it.h, it.radius, it.color);
				else
					graph_fill_rect(g, ix, iy, it.w, it.h, it.color);
				break;
			case Item::Frame:
				ControlUtil::contourRound(g, ix, iy, it.w, it.h, it.radius,
						it.thickness, it.color);
				break;
			case Item::HLine:
				graph_fill_rect(g, ix, iy, it.w, 1, it.color);
				break;
			case Item::Code: {
				ControlUtil::fillRound(g, ix, iy, it.w, it.h, it.radius > 0 ? it.radius : 10, it.color);
				grect_t old = g->clip;
				graph_set_clip(g, ix, iy, it.w, it.h);
				int pad = 12;
				if(!it.label.empty()) {
					int lfs = 11;
					int lw = textWidth(it.label, fontMono, lfs);
					MarkdownMath::Metrics lm = MarkdownMath::fontMetrics(fontMono, lfs);
					int lx = ix + it.w - pad - lw;
					int ly = iy + 8;
					const char* p = it.label.c_str();
					while(*p != 0) {
						uint32_t cp = 0;
						int len = MarkdownMath::utf8Decode(p, cp);
						if(len <= 0)
							break;
						uint32_t adv = 0;
						graph_draw_unicode_font_ex(g, lx, ly, cp, fontMono,
								(uint32_t)lfs, COL_CODE_LABEL, 0, 0, &adv, NULL);
						lx += (int)adv;
						p += len;
					}
					(void)lm;
				}
				int lineH = it.fontSize + 7;
				int y0 = iy + pad + (it.label.empty() ? 0 : 20);
				for(size_t li = 0; li < it.codeLines.size(); li++) {
					int penX = ix + pad;
					const string& line = it.codeLines[li];
					size_t pos = 0;
					int cy = y0 + (int)li * lineH;
					while(pos < line.size()) {
						uint32_t cp = 0;
						int len = MarkdownMath::utf8Decode(line.c_str() + pos, cp);
						if(len <= 0)
							break;
						if(cp == '\t') {
							penX += it.fontSize * 2;
							pos += (size_t)len;
							continue;
						}
						uint32_t adv = 0;
						graph_draw_unicode_font_ex(g, penX, cy, cp, fontMono,
								(uint32_t)it.fontSize, COL_CODE_FG, 0, 0, &adv, NULL);
						penX += (int)adv;
						pos += (size_t)len;
					}
				}
				g->clip = old;
				break;
			}
			case Item::Image:
				if(it.image != NULL)
					graph_blt_alpha(it.image, 0, 0, it.image->w, it.image->h,
							g, ix, iy, it.w, it.h, 0xff);
				break;
			case Item::Math:
				if(it.math) {
					int mx = ix + (it.w - it.math->width) / 2;
					int baseY = iy + it.math->ascent;
					MarkdownMath::draw(g, it.math.get(), mx, baseY, bodyColor, fontBody);
				}
				break;
			case Item::Check: {
				if(it.checked) {
					ControlUtil::fillRound(g, ix, iy, it.w, it.h, 3, COL_ACCENT);
					int t = 2;
					int x1 = ix + it.w * 22 / 100, y1 = iy + it.h * 52 / 100;
					int x2 = ix + it.w * 43 / 100, y2 = iy + it.h * 72 / 100;
					int x3 = ix + it.w * 78 / 100, y3 = iy + it.h * 30 / 100;
					graph_wline(g, x1, y1, x2, y2, t, 0xffffffff);
					graph_wline(g, x2, y2, x3, y3, t, 0xffffffff);
				}
				else {
					ControlUtil::fillRound(g, ix, iy, it.w, it.h, 3, 0xffffffff);
					ControlUtil::contourRound(g, ix, iy, it.w, it.h, 3, 1,
							COL_CHECK_BORDER);
				}
				break;
			}
			case Item::TableBG: {
				for(size_t r = 0; r < it.tableY.size(); r++) {
					int ry = oy + it.tableY[r] - scrollY;
					int rh = it.tableH[r];
					if(r == 0)
						ControlUtil::fillRound(g, ix, ry, it.w, rh, 8, COL_TABLE_HEAD_BG);
					else if((r % 2) == 0)
						graph_fill_rect(g, ix, ry, it.w, rh, COL_TABLE_ALT_BG);
					if(r > 0)
						graph_fill_rect(g, ix, ry, it.w, 1, COL_TABLE_BORDER);
				}
				ControlUtil::contourRound(g, ix, iy, it.w, it.h, 8, 1, COL_TABLE_BORDER);
				break;
			}
			}
		}
	}
};

/* ------------------------------------------------------------------ */
/* Markdown widget                                                     */
/* ------------------------------------------------------------------ */
Markdown::Markdown(const string& text)
	: impl(new Impl()), source(text), fontSize(15), textColor(0), hasTextColor(false) {
	setMarkdown(text);
}

Markdown::~Markdown() {
	delete impl;
	impl = NULL;
}

void Markdown::invalidate() {
	if(impl == NULL)
		return;
	impl->layoutDirty = true;
	impl->layoutWidth = -1;
	updateScroller();
	update();
}

void Markdown::setMarkdown(const string& text) {
	source = text;
	if(impl == NULL)
		impl = new Impl();
	impl->blocks.clear();
	impl->roots.clear();
	impl->clearItems();
	vector<string> lines = splitLines(source);
	parseBlocks(lines, impl->blocks, impl->roots);
	impl->layoutDirty = true;
	impl->layoutWidth = -1;
	impl->scrollY = 0;
	updateScroller();
	update();
}

void Markdown::setBasePath(const std::string& path) {
	basePath = path;
	if(impl != NULL)
		impl->basePath = path;
	invalidate();
}

void Markdown::render() {
	if(impl == NULL)
		return;
	impl->layoutDirty = true;
	impl->layoutWidth = -1;
	update();
}

void Markdown::ensureLayout(int width, int height) {
	if(impl == NULL)
		return;
	impl->viewportH = height;
	int contentW = width;
	if(contentW < 60)
		contentW = 60;
	if(impl->layoutDirty || impl->layoutWidth != contentW) {
		impl->baseSize = fontSize > 0 ? (int)fontSize : 15;
		impl->layout(contentW);
		updateScroller();
	}
	int maxS = impl->contentHeight > height ? impl->contentHeight - height : 0;
	if(impl->scrollY > maxS)
		impl->scrollY = maxS;
	if(impl->scrollY < 0)
		impl->scrollY = 0;
}

void Markdown::scrollTo(int y) {
	if(impl == NULL)
		return;
	int maxS = impl->contentHeight > impl->viewportH ? impl->contentHeight - impl->viewportH : 0;
	if(y < 0) y = 0;
	if(y > maxS) y = maxS;
	if(y == impl->scrollY)
		return;
	impl->scrollY = y;
	updateScroller();
	RootWidget* root = getRoot();
	if(root != NULL)
		root->markFull();
	else
		update();
}

void Markdown::onRepaint(graph_t* g, XTheme* theme, const grect_t& r) {
	if(impl == NULL)
		return;
	if(hasStyle())
		paintStyle(g, theme, r, false);
	else if(theme != NULL)
		graph_fill_rect(g, r.x, r.y, r.w, r.h, theme->basic.docBGColor);

	const Style* s = computedStyle();
	int insetL = ControlUtil::insetLeft(s);
	int insetR = ControlUtil::insetRight(s);
	int insetT = ControlUtil::insetTop(s);
	int insetB = ControlUtil::insetBottom(s);
	int contentX = r.x + insetL;
	int contentY = r.y + insetT;
	int viewW = r.w - insetL - insetR;
	int viewH = r.h - insetT - insetB;
	if(viewW <= 0 || viewH <= 0)
		return;
	uint32_t col = hasTextColor ? textColor :
			((s != NULL && s->hasColor) ? s->color : 0xff1e293b);
	if(impl->bodyColor != col) {
		impl->bodyColor = col;
		impl->layoutDirty = true;
	}
	int contentW = viewW - 12;
	if(contentW < 40)
		contentW = 40;
	ensureLayout(contentW, viewH);

	grect_t oldClip = g->clip;
	graph_set_clip(g, contentX, contentY, contentW, viewH);
	impl->drawContent(g, contentX, contentY);
	g->clip = oldClip;

	/* built-in scrollbar */
	if(impl->contentHeight > viewH && viewH > 30) {
		int barW = 6;
		int inset = 4;
		int trackX = r.x + r.w - barW - inset;
		int trackY = r.y + inset;
		int trackH = r.h - inset * 2;
		int thumbH = (int)((long long)trackH * viewH / impl->contentHeight);
		if(thumbH < 32) thumbH = 32;
		if(thumbH > trackH) thumbH = trackH;
		int maxS = impl->contentHeight - viewH;
		int thumbY = trackY + (maxS > 0 ? (int)((long long)(trackH - thumbH) * impl->scrollY / maxS) : 0);
		graph_fill_round(g, trackX, trackY, barW, trackH, barW / 2, COL_SCROLL_TRACK);
		graph_fill_round(g, trackX, thumbY, barW, thumbH, barW / 2, COL_SCROLL_THUMB);
	}
}

bool Markdown::onMouse(xevent_t* ev) {
	if(impl == NULL)
		return false;
	if(ev->state == MOUSE_STATE_MOVE) {
		uint32_t btn = (uint32_t)ev->value.mouse.button;
		if(btn == MOUSE_BUTTON_SCROLL_UP) {
			scrollTo(impl->scrollY - 56);
			return true;
		}
		if(btn == MOUSE_BUTTON_SCROLL_DOWN) {
			scrollTo(impl->scrollY + 56);
			return true;
		}
		return false;
	}
	gpos_t ipos = getInsidePos(ev->value.mouse.x, ev->value.mouse.y);
	int maxS = impl->contentHeight > impl->viewportH ? impl->contentHeight - impl->viewportH : 0;
	int inset = 4;
	int trackH = area.h - inset * 2;
	int viewH = impl->viewportH > 0 ? impl->viewportH : area.h;
	int thumbH = impl->contentHeight > 0 ? (int)((long long)trackH * viewH / impl->contentHeight) : 0;
	if(thumbH < 32) thumbH = 32;
	if(thumbH > trackH) thumbH = trackH;
	if(ev->state == MOUSE_STATE_DOWN) {
		RootWidget* root = getRoot();
		if(root != NULL)
			root->focus(this);
		if(maxS > 0 && ipos.x >= area.w - 14) {
			int thumbY = inset + (int)((long long)(trackH - thumbH) * impl->scrollY / maxS);
			impl->barDrag = true;
			impl->contentDrag = false;
			if(ipos.y >= thumbY && ipos.y < thumbY + thumbH) {
				impl->barGrab = ipos.y - thumbY;
			}
			else {
				impl->barGrab = thumbH / 2;
				int ty = ipos.y - inset - impl->barGrab;
				int span = trackH - thumbH;
				if(span < 1) span = 1;
				if(ty < 0) ty = 0;
				if(ty > span) ty = span;
				scrollTo((int)((long long)ty * maxS / span));
			}
			return true;
		}
		if(ipos.y >= 0 && ipos.y < area.h) {
			impl->contentDrag = true;
			impl->barDrag = false;
			impl->dragStartY = ipos.y;
			impl->dragStartScroll = impl->scrollY;
			return true;
		}
		return false;
	}
	if(ev->state == MOUSE_STATE_DRAG) {
		if(impl->barDrag && maxS > 0) {
			int span = trackH - thumbH;
			if(span > 0) {
				int ty = ipos.y - inset - impl->barGrab;
				if(ty < 0) ty = 0;
				if(ty > span) ty = span;
				scrollTo((int)((long long)ty * maxS / span));
			}
			return true;
		}
		if(impl->contentDrag) {
			scrollTo(impl->dragStartScroll - (ipos.y - impl->dragStartY));
			return true;
		}
		return false;
	}
	if(ev->state == MOUSE_STATE_UP || ev->state == MOUSE_STATE_CLICK) {
		if(impl->barDrag || impl->contentDrag) {
			impl->barDrag = false;
			impl->contentDrag = false;
			return true;
		}
	}
	return false;
}

bool Markdown::onIM(xevent_t* ev) {
	if(impl == NULL || ev->state != XIM_STATE_PRESS)
		return false;
	uint32_t k = ev->value.im.value;
	int page = area.h > 100 ? area.h - 60 : 60;
	if(k == KEY_DOWN) {
		scrollTo(impl->scrollY + 60);
		return true;
	}
	if(k == KEY_UP) {
		scrollTo(impl->scrollY - 60);
		return true;
	}
	if(k == KEY_HOME) {
		scrollTo(0);
		return true;
	}
	if(k == KEY_END) {
		scrollTo(impl->contentHeight);
		return true;
	}
	if(k == KEY_SPACE) {
		scrollTo(impl->scrollY + page);
		return true;
	}
	return false;
}

void Markdown::onResize() {
	if(impl == NULL)
		return;
	impl->layoutDirty = true;
	impl->layoutWidth = -1;
	updateScroller();
}

bool Markdown::onScroll(int step, bool horizontal) {
	if(impl == NULL || horizontal)
		return false;
	int before = impl->scrollY;
	scrollTo(impl->scrollY + step * 60);
	return impl->scrollY != before;
}

bool Markdown::onScrollPixels(int dx, int dy) {
	(void)dx;
	if(impl == NULL)
		return false;
	int before = impl->scrollY;
	scrollTo(impl->scrollY + dy);
	return impl->scrollY != before;
}

void Markdown::updateScroller() {
	if(impl == NULL)
		return;
	uint32_t range = impl->contentHeight > 0 ? (uint32_t)impl->contentHeight : 0;
	uint32_t pos = impl->scrollY > 0 ? (uint32_t)impl->scrollY : 0;
	uint32_t view = impl->viewportH > 0 ? (uint32_t)impl->viewportH :
			(area.h > 0 ? (uint32_t)area.h : 0);
	setScrollerInfo(range, pos, view, false);
}

} /* namespace Ewok */
