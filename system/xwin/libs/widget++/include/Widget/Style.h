#ifndef EWOK_WIDGET_STYLE_H
#define EWOK_WIDGET_STYLE_H
#include <stdint.h>

namespace Ewok {
struct StyleTheme {
    uint32_t surface, primary, secondary, accent, onAccent, line;
    static StyleTheme defaults(bool dark);
};

struct StyleOp { uint32_t value; uint8_t field, states, breakpoint, semantic; };
struct StyleProgram { const StyleOp* ops; unsigned count; };

// Negative values mean unset, except dimensions where -2 means 100%.
struct Style {
    enum State { Hover=1, Active=2, Focus=4, Disabled=8, Dark=16 };
    enum Align { Start=0, Center=1, End=2, Between=3, Stretch=4, Around=5, Evenly=6 };
    enum Direction { Right=0, Down, Left, Up, DownRight, DownLeft, UpRight, UpLeft };
    int gradient;
    uint32_t from, via, to;
    bool hasFrom, hasVia, hasTo;
    bool hasGradient() const { return gradient>=Right && gradient<=UpLeft && hasFrom && hasTo; }
    uint32_t gradientColor(int x,int y,int w,int h) const;
    uint32_t background, color, borderColor;
    bool hasBackground, hasColor, hasBorderColor;
    int width, height, minWidth, minHeight, maxWidth, maxHeight;
    int paddingLeft, paddingRight, paddingTop, paddingBottom;
    int marginLeft, marginRight, marginTop, marginBottom;
    int gap, flex, row, wrap, align, justify;
    int fontSize, bold, textAlign, lineHeight;
    int radius, borderWidth, opacity, shadow, duration;
    int absolute, overflowHidden;
    int top, bottom, left, right; // -32768 when unset
    int columns;
    // opacity is a percentage; shadow is a suggested extent in pixels.
    static Style resolve(const char* classes, unsigned state=0, int viewport=0,
                         const StyleTheme* theme=0);
    static Style resolve(const StyleProgram& program, unsigned state=0, int viewport=0,
                         const StyleTheme* theme=0);
    static void clearCache();
};
}
#endif
