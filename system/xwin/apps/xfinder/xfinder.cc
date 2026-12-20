#include <Widget/WidgetWin.h>
#include <Widget/WidgetX.h>
#include <WidgetEx/FileWidget.h>
#include <x++/X.h>
#include <unistd.h>
#include <ewoksys/proc.h>
#include <elf/elf.h>
#include <graph/graph_png.h>
#include <dirent.h>
#include <string>

using namespace std;
using namespace Ewok;

class FileManager: public FileWidget {
public:
	FileManager(uint32_t itemSize) : FileWidget(itemSize) {}

private:
	bool check_elf(const string& fname) {
		elf_header_t header;
		if(elf_read_header(fname.c_str(), &header) != 0)
			return false;

		int pid = fork();
		if(pid == 0)  {
			proc_detach();
			proc_exec(fname.c_str());
			exit(0);
		}
		return true;
	}

protected:
	void onFile(const string& fname, const string& open_with) {
		if(check_elf(fname))
			return;

		char cmd[FS_FULL_NAME_MAX+1] = "";
		if(open_with.length() == 0)
			return;

		snprintf(cmd, FS_FULL_NAME_MAX, "%s \"%s\"", open_with.c_str(), fname.c_str());
		int pid = fork();
		if(pid == 0)  {
			proc_detach();
			setenv("X_APP_NAME", open_with.c_str());
			proc_exec(cmd);
			exit(0);
		}
	}

	void onPath(const string& pathname) {
	}
};

int main(int argc, char** argv) {
	X x;
	WidgetWin win;
	RootWidget* root = new RootWidget();
	win.setRoot(root);
	root->setType(Container::VERTICAL);
	

	/* scale the file grid item size on high-DPI screens, same as xlauncher */
	FileManager* fm = new FileManager(X::hidpiSize(72));
	root->add(fm);
	root->focus(fm);

	if(!win.open(&x, -1, -1, -1, 0, 0, "xfinder", XWIN_STYLE_NORMAL)) {
		/*no window means no work: exiting beats spinning headless with a
		  window that was never created (out of shm on a 4K screen)*/
		fprintf(stderr, "xfinder: cannot open window\n");
		return 1;
	}
	/*window shows right away; directory entries are loaded and drawn
	  progressively inside the event loop. An optional path argument selects
	  the starting directory; loadDir falls back to "/" if it is missing or
	  invalid.*/
	const char* startPath = (argc > 1 && argv[1][0] != 0) ? argv[1] : "/";
	fm->loadDir(startPath);
	widgetXRun(&x, &win);
	return 0;
}
