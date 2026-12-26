#ifndef EWOK_WIDGET_STYLE_H
#define EWOK_WIDGET_STYLE_H
#include <stdint.h>

namespace Ewok {
struct StyleTheme {
    uint32_t surface, primary, secondary, accent, onAccent, line;
    static StyleTheme defaults(bool dark);
};

struct StyleOp { uint32_t value; uint8_t field; uint32_t states; uint8_t breakpoint, semantic; };
struct StyleProgram { const StyleOp* ops; unsigned count; };

// Negative values mean unset, except dimensions where -2 means 100%.
struct Style {
    enum State { Hover=1, Active=2, Focus=4, Disabled=8, Dark=16, First=32, Last=64,
                 Odd=128, Even=256, GroupHover=512, GroupActive=1024, GroupFocus=2048,
                 PeerHover=4096, PeerActive=8192, PeerFocus=16384, PeerDisabled=32768,
                 Only=65536, Checked=131072, PeerChecked=262144, Indeterminate=524288,
                 Selected=1048576, Expanded=2097152, Pressed=4194304,
                 FocusVisible=8388608, FocusWithin=16777216 };
    enum Align { Start=0, Center=1, End=2, Between=3, Stretch=4, Around=5, Evenly=6 };
    enum Direction { Right=0, Down, Left, Up, DownRight, DownLeft, UpRight, UpLeft, Radial, Conic };
    int gradient;
    int stop; // end percentage; zero means 100
    enum Animation { None=0, Spin, Ping, Pulse, Bounce };
    int animation, rotate, scale, translateX, translateY, skewX, skewY;
    int shadowX, shadowY, shadowSpread;
    uint32_t shadowColor;
    bool hasShadowColor, insetShadow, group, peer;
    struct Frame { int rotate, scale, translateX, translateY, opacity, skewX, skewY; };
    // Scale and opacity are percentages. Translation uses pixels and rotation degrees.
    Frame sample(unsigned elapsedMs, int width, int height) const;
    static uint32_t mix(uint32_t from, uint32_t to, unsigned elapsedMs, unsigned durationMs);
    uint32_t from, via, to;
    bool hasFrom, hasVia, hasTo;
    bool hasGradient() const { return gradient>=Right && gradient<=Conic && hasFrom && hasTo; }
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
