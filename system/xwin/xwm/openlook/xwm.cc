#include "OpenLookWM.h"
#include <x/x.h>
using namespace Ewok;

int main(int argc, char** argv) {
	(void)argc;
	(void)argv;

	OpenLookWM xwm;
	xwm.loadTheme();
	xwm.run();
	return 0;
}
