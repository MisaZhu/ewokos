#ifndef WIDGET_MARKDOWN_HH
#define WIDGET_MARKDOWN_HH

#include <Widget/Scrollable.h>
#include <string>

namespace Ewok {

/* Markdown renderer widget.
 *
 * Parses a CommonMark/GFM-style document (headings, emphasis, lists, task
 * lists, code blocks, block quotes, tables, links, images, fenced SVG
 * diagrams, raw <svg> blocks) plus inline ($...$) and display ($$...$$)
 * TeX math.  The document is laid out for the widget width and painted with
 * the FreeType/graph stack; content scrolls with the wheel, pointer drag,
 * the built-in scrollbar, or arrow keys / Home / End when focused.
 */
class Markdown: public Scrollable {
public:
	Markdown(const std::string& text = "");
	virtual ~Markdown();

	void setMarkdown(const std::string& text);
	const std::string& getMarkdown() const { return source; }
	void setBasePath(const std::string& path);
	void setFontSize(uint32_t size) { fontSize = size; invalidate(); }
	void setTextColor(uint32_t color) { textColor = color; hasTextColor = true; invalidate(); }
	void render();

	const char* styleType() const override { return "Markdown"; }

protected:
	void onRepaint(graph_t* g, XTheme* theme, const grect_t& r) override;
	bool onMouse(xevent_t* ev) override;
	bool onIM(xevent_t* ev) override;
	void onResize() override;
	bool onScroll(int step, bool horizontal) override;
	bool onScrollPixels(int dx, int dy) override;
	void updateScroller() override;

private:
	struct Impl;
	Impl* impl;
	void scrollTo(int y);
	std::string source;
	std::string basePath;
	uint32_t fontSize;
	uint32_t textColor;
	bool hasTextColor;

	void invalidate();
	void ensureLayout(int width, int height);
};

}

#endif
