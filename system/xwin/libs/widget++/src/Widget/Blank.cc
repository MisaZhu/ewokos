#include <Widget/Blank.h>

namespace Ewok {

void Blank::onRepaint(graph_t* g, XTheme* theme, const grect_t& r) {
	if(hasStyle())
		paintStyle(g, theme, r);
}

Blank::Blank() {
}

}