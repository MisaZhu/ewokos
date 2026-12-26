#include <Widget/NumberInput.h>
#include <x++/X.h>
#include <stdio.h>
#include <stdlib.h>
using namespace Ewok;

NumberInput::NumberInput(int v, int minV, int maxV, int stepV)
		: value(v), minValue(minV), maxValue(maxV), step(stepV > 0 ? stepV : 1) {
	setType(Container::HORIZONTAL);
	alpha = true;
	if(value < minValue) value = minValue;
	if(value > maxValue) value = maxValue;

	minusButton = new LabelButton("-");
	plusButton = new LabelButton("+");
	edit = new EditLine();
	minusButton->fix(X::hidpiSize(22), 0);
	plusButton->fix(X::hidpiSize(22), 0);
	minusButton->setOnClick([this]() { applyValue(value - step, true); });
	plusButton->setOnClick([this]() { applyValue(value + step, true); });
	edit->setOnSubmit([this](const string& text) {
		applyValue(atoi(text.c_str()), true);
	});
	Container::add(minusButton);
	Container::add(edit);
	Container::add(plusButton);
	syncText();
}

void NumberInput::syncText() {
	char buf[32];
	snprintf(buf, sizeof(buf), "%d", value);
	if(edit != NULL)
		edit->setContent(buf);
}

void NumberInput::applyValue(int v, bool notify) {
	if(v < minValue) v = minValue;
	if(v > maxValue) v = maxValue;
	bool changed = (v != value);
	value = v;
	syncText();
	if(changed && notify && onChange)
		onChange(value);
	update();
}

void NumberInput::setValue(int v) {
	applyValue(v, false);
}

void NumberInput::setRange(int minV, int maxV, int stepV) {
	minValue = minV;
	maxValue = maxV < minV ? minV : maxV;
	step = stepV > 0 ? stepV : 1;
	applyValue(value, false);
}
