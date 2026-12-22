#include <fcntl.h>
#include <unistd.h>
#include <x++/X.h>
#include <Widget/Label.h>
#include <Widget/LabelButton.h>
#include <Widget/WidgetX.h>
#include "ui_model.h"
#include "ui.h"

using namespace Ewok;

static UiModel models[2];
static UiModel* active;
static Widget* widgets[UiModel::MAX_NODES];

static void refreshLabels() {
	char caption[1024];
	for (int i = 0; i < active->count; ++i) {
		if (!active->render(i, caption, sizeof caption)) continue;
		if (active->nodes[i].kind == 'T')
			static_cast<Label*>(widgets[i])->setLabel(caption);
		else
			static_cast<LabelButton*>(widgets[i])->setLabel(caption);
	}
}

class ActionButton : public LabelButton {
	int index;
	bool onMouse(xevent_t* event) override {
		if (event->state == MOUSE_STATE_CLICK && active->press(index)) {
			refreshLabels();
			getRoot()->update();
		}
		return LabelButton::onMouse(event);
	}
public:
	explicit ActionButton(int index) : index(index) {}
};

class NativeWindow : public WidgetWin {
	const char* path;
	void onTimer(uint32_t, uint32_t) override {
		if (!path) return;
		int fd = ::open(path, O_RDONLY);
		if (fd < 0) return;
		static char data[UiModel::MAX_BYTES+1], previous[sizeof data];
		static size_t previousSize;
		size_t size = 0;
		while (size < sizeof data) {
			size_t left = sizeof data - size;
			int n = read(fd, data + size, left < 4096 ? left : 4096);
			if (n <= 0) {
				if (n < 0) size = 0;
				break;
			}
			size += n;
		}
		::close(fd);
		if (!size || (size == previousSize && !memcmp(data, previous, size))) return;
		memcpy(previous, data, size);
		previousSize = size;
		if (!install(data, size)) fprintf(stderr, "nsh-native: invalid UI, keeping current view\n");
	}

public:
	explicit NativeWindow(const char* file) : path(file) {}

	bool install(const char* data, size_t size) {
		UiModel* next = active == &models[0] ? &models[1] : &models[0];
		if (!next->parse(data, size, active)) return false;
		// WidgetX keeps a root pointer across doTimer() and repaintWin().
		// Replace only the children so the pointer remains valid.
		RootWidget* tree = getRoot();
		tree->clear();
		tree->setType(Container::VERTICAL);
		for (int i = 0; i < next->count; ++i) {
			const auto& node = next->nodes[i];
			Container* parent = node.parent < 0 ? tree : static_cast<Container*>(widgets[node.parent]);
			if (node.kind == 'V') {
				auto* view = new Container();
				view->setType(!strcmp(node.text, "row") ? Container::HORIZONTAL : Container::VERTICAL);
				widgets[i] = view;
			} else if (node.kind == 'B') widgets[i] = new ActionButton(i);
			else widgets[i] = new Label();
			parent->add(widgets[i]);
		}
		active = next;
		refreshLabels();
		if (xwin && xwin->xinfo) {
			auto* info = xwin->xinfo;
			memcpy(info->title, active->title, strlen(active->title) + 1);
			tree->resizeTo(info->wsr.w, info->wsr.h);
			tree->update();
		}
		return true;
	}
};

int main(int argc, char** argv) {
	X x;
	NativeWindow win(argc > 1 ? argv[1] : nullptr);
	if (!win.install(nsh_ui, sizeof nsh_ui - 1)) return 1;
	if (!win.open(&x, -1, -1, -1, 420, 300, active->title, XWIN_STYLE_NORMAL)) return 1;
	if (argc > 1) win.setTimer(4);
	widgetXRun(&x, &win);
	return 0;
}
