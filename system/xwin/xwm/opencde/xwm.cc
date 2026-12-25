#include "OpenCDEWM.h"
#include <x/x.h>

using namespace Ewok;

int main(int argc, char** argv) {
	OpenCDEWM xwm;
	/*the WM theme follows this executable's own name, not the x theme*/
	xwm.loadTheme(argc > 0 ? argv[0] : NULL);
	xwm.run();
	return 0;
}
