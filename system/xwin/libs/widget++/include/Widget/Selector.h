#ifndef EWOK_WIDGET_SELECTOR_H
#define EWOK_WIDGET_SELECTOR_H
#include <Widget/Style.h>
namespace Ewok {
// Borrowed strings and elements must live through matching.
struct StyleElement {
    const char *type, *id, *classes;
    unsigned state, index, count; // 1-based index among siblings; 0 if unknown
    const StyleElement *parent, *previous;
    const char *(*attribute)(const StyleElement*,const char* name);
    void *data;
};
struct StyleRule { const char *selector, *classes; };
struct StyleSheet {
    const StyleRule* rules;
    unsigned count;
    static bool matches(const char* selector, const StyleElement& element);
    // Append applicable classes in cascade order plus own classes. False on overflow.
    bool collect(const StyleElement& element, char* out, unsigned capacity) const;
    Style resolve(const StyleElement& element, int viewport=0, const StyleTheme* theme=0) const;
};
}
#endif
