#ifndef WIDGET_NUMBER_INPUT_HH
#define WIDGET_NUMBER_INPUT_HH

#include <Widget/Container.h>
#include <Widget/LabelButton.h>
#include <Widget/EditLine.h>
#include <functional>
#include <string>

using namespace std;
namespace Ewok {

/* Numeric input with decrement/increment buttons and a text field. */
class NumberInput: public Container {
	LabelButton* minusButton;
	LabelButton* plusButton;
	EditLine* edit;
	int value;
	int minValue;
	int maxValue;
	int step;
	std::function<void(int)> onChange;
	void applyValue(int v, bool notify);
	void syncText();
public:
	const char* styleType() const override { return "NumberInput"; }
	NumberInput(int value = 0, int minValue = 0, int maxValue = 100, int step = 1);

	void setValue(int v);
	int getValue() const { return value; }
	void setRange(int minV, int maxV, int stepV = 1);
	void setOnChange(const std::function<void(int)>& fn) { onChange = fn; }
	EditLine* getEdit() const { return edit; }
	LabelButton* getMinusButton() const { return minusButton; }
	LabelButton* getPlusButton() const { return plusButton; }
};

}
#endif
