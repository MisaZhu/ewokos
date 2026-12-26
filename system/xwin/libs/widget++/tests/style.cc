/* Host-side checks for the Tailwind utility resolver used by Widget++. */
#include <Widget/Style.h>
#include <assert.h>
#include <stdio.h>
using namespace Ewok;

int main() {
	Style s = Style::resolve("p-4 px-2.5 pt-[7px] ml-1 gap-0.5 w-full h-[31px] rounded-xl");
	assert(s.paddingLeft == 10 && s.paddingRight == 10 && s.paddingTop == 7 && s.paddingBottom == 16);
	assert(s.marginLeft == 4 && s.gap == 2 && s.width == -2 && s.height == 31 && s.radius == 12);

	StyleTheme custom = StyleTheme::defaults(false);
	custom.accent = 0xff34abcd;
	assert(Style::resolve("bg-accent", 0, 0, &custom).background == custom.accent);

	const char* cls = "bg-accent hover:bg-blue-600 md:dark:hover:bg-red-500 px-3 py-1.5";
	for(unsigned state = 0; state < 32; state++) {
		for(int width = 767; width < 769; width++) {
			uint32_t expected = (state & Style::Hover) ?
				(width >= 768 && (state & Style::Dark) ? 0xffef4444 : 0xff2563eb) :
				StyleTheme::defaults(state & Style::Dark).accent;
			s = Style::resolve(cls, state, width);
			assert(s.background == expected && s.paddingLeft == 12 && s.paddingTop == 6);
		}
	}

	s = Style::resolve("flex flex-col items-center justify-between gap-2 p-4 rounded-2xl "
			"bg-slate-900 text-white font-bold text-2xl shadow-lg border border-slate-700");
	assert(s.row == 0 && s.align == Style::Center && s.justify == Style::Between && s.gap == 8);
	assert(s.paddingLeft == 16 && s.radius == 16 && s.background == 0xff0f172a);
	assert(s.hasColor && s.color == 0xffffffff && s.bold == 1 && s.fontSize == 24);
	assert(s.shadow == 10 && s.borderWidth == 1 && s.hasBorderColor && s.borderColor == 0xff334155);

	s = Style::resolve("bg-gradient-to-r from-indigo-500 via-violet-500 to-sky-500");
	assert(s.hasGradient() && s.gradient == Style::Right && s.hasVia);
	s = Style::resolve("bg-[#505050ff] text-[#ffffff]");
	assert(s.hasBackground && s.background == 0xff505050);
	s = Style::resolve("sm:flex-row flex-col", 0, 640);
	assert(s.row == 1);
	s = Style::resolve("disabled:opacity-40", Style::Disabled);
	assert(s.opacity == 40);
	s = Style::resolve("indeterminate:bg-blue-500 selected:bg-indigo-500 aria-expanded:border-2 aria-pressed:opacity-60 focus-within:bg-slate-100",
			Style::Indeterminate | Style::Selected | Style::Expanded | Style::Pressed | Style::FocusWithin);
	assert(s.background == 0xfff1f5f9 && s.borderWidth == 2 && s.opacity == 60);
	assert(Style::resolve("indeterminate:bg-blue-500", Style::Indeterminate).background == 0xff3b82f6);
	assert(Style::resolve("selected:bg-indigo-500", Style::Selected).background == 0xff6366f1);
	assert(Style::resolve("checked:bg-red-500", Style::Indeterminate).background != 0xffef4444);
	puts("WIDGET_STYLE_OK");
	return 0;
}
