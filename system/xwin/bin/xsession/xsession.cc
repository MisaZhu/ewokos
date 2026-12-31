#include <stdio.h>
#include <unistd.h>
#include <stdlib.h>
#include <string.h>
#include <string>
#include <ewoksys/keydef.h>
#include <ewoksys/session.h>
#include <ewoksys/klog.h>
#include <ewoksys/core.h>
#include <ewoksys/proc.h>
#include <graph/graph_image.h>
#include <x++/X.h>

using namespace Ewok;

static void run_xinit(session_info_t* info) {
	if(info != NULL) {
		/* The whole desktop inherits this identity. If we cannot assume the
		   session account, fail closed instead of exec'ing xinit.rd with the
		   launcher's (root) uid and turning every session app into root. */
		if(setgid(info->gid) != 0 || setuid(info->uid) != 0) {
			slog("xsession: cannot assume user %s (uid %d): setgid/setuid failed\n",
					info->user, info->uid);
			exit(-1);
		}
		setenv("HOME", info->home);
		/* USER lets session apps (e.g. setup's /home/$USER/.setup store)
		   resolve the account the same way login/sshd sessions do */
		setenv("USER", info->user);
	}

	proc_exec("/bin/shell /etc/x/xinit.rd");
}

class XSession : public XWin {
	std::string username;
	std::string password;
	std::string errMsg;
	graph_t *logoUser, *logoPasswd;
	bool passwordMode;

	int login() {
		session_info_t info;
		int res = session_check(username.c_str(), password.c_str(), &info);
		if(res != 0)
			return res;

		close();
		run_xinit(&info);
		return 0;
	}

	void drawBG(graph_t* g) {
		graph_draw_dot_pattern(g, 0, 0, g->w, g->h,
				theme.basic.bgColor, theme.basic.fgColor, 2, 1);
	}

	void drawFrame(graph_t* g, const grect_t& r) {
		font_t* font = theme.getFont();
		graph_fill_round_3d(g, r.x-2, r.y-2, r.w+4, r.h+4, 10, 1, theme.basic.bgColor, false);
		graph_fill_round_3d(g, r.x, r.y, r.w, theme.basic.fontSize+8, 10, 1, 0xffffbb88, true);
		graph_draw_text_font(g, r.x+8, r.y+2,
				"EwokOS(M-kernel)", font, theme.basic.fontSize, theme.basic.fgColor);

		graph_t* logo = logoUser;
		if(passwordMode)
			logo = logoPasswd;
		graph_blt_alpha(logo, 0, 0, logo->w, logo->h,
				g, r.x+r.w-logo->w, r.y, logo->w, logo->h, 0xff);
		//graph_box_3d(g, r.x, r.y, r.w, r.h, theme.basic.bgColor, false);
	}

	void drawInput(graph_t* g, const grect_t& r, const char* title, const char* input) {
		font_t* font = theme.getFont();

		int y = r.y + theme.basic.fontSize+16;
		graph_draw_text_font(g, r.x+8, y, 
				title, font, theme.basic.fontSize , theme.basic.fgColor);

		y += theme.basic.fontSize+8;
		graph_fill_round_3d(g, r.x+2, y, r.w-4, theme.basic.fontSize+8, 10, 1, 0xffdddddd, true);
		y += 4;

		if(passwordMode) {
			std::string pwd;
			int len = strlen(input);
			if(len > 0) {
				int i;
				for(i=0; i<(len-1); i++)
					pwd += '*';
				pwd += input[i];
				graph_draw_text_font_align(g, r.x, y, r.w, theme.basic.fontSize,
						pwd.c_str(), font, theme.basic.fontSize, theme.basic.fgColor, FONT_ALIGN_CENTER);
			}
		}
		else
			graph_draw_text_font_align(g, r.x, y, r.w, theme.basic.fontSize,
					input, font, theme.basic.fontSize, theme.basic.fgColor, FONT_ALIGN_CENTER);

		if(errMsg.length() != 0) {
			y += theme.basic.fontSize + 8;
			graph_draw_text_font_align(g, r.x, y, r.w, theme.basic.fontSize, 
					errMsg.c_str(), font, theme.basic.fontSize, 0xffff0000, FONT_ALIGN_CENTER);
		}
	}

protected:
	void onRepaint(graph_t* g) {
		font_t* font = theme.getFont();
		const char* input = passwordMode ? password.c_str() : username.c_str();
		const char* title = passwordMode ? "password" : "username";

		uint32_t tw = 0;
		uint32_t iw = 0;
		uint32_t ih = theme.basic.fontSize + 2;
		font_text_size(title, font, theme.basic.fontSize, &tw, NULL);
		font_text_size(input, font, theme.basic.fontSize, &iw, NULL);
		if(iw < 180)
			iw = 180;

		uint32_t fw = iw+64;
		uint32_t fh = ih * 5;
		if(errMsg.length() != 0)
			fh += ih;

		grect_t frameR = { (g->w - fw) / 2, (g->h - fh) / 2, fw, fh };

		drawBG(g);
		drawFrame(g, frameR);
		drawInput(g, frameR, title, input);
	}

	void onEvent(xevent_t* ev) {
		if(ev->type == XEVT_IM && ev->state == XIM_STATE_PRESS) {
			std::string &input = passwordMode ? password:username;
			int c = ev->value.im.value;
			int len = input.length();

			if(c == KEY_BACKSPACE || c == CONSOLE_LEFT) {
				if(len > 0)
					input = input.substr(0, len-1);
				errMsg = "";
			}
			else if(c == KEY_ENTER) {
				if(!passwordMode) {
					if(username.length() == 0)
						return;

					int res = login();
					if(res == SESSION_ERR_PWD) {
						passwordMode = true;
						errMsg = "";
					}
					else if(res == SESSION_ERR_USR) {
						password = "";
						errMsg = "User not existed!";
						passwordMode = false;
					}
				}
				else {
					if(login() != 0) {
						username = "";
						password = "";
						errMsg = "Wrong password!";
						passwordMode = false;
					}
				}
			}
			else if(c > 20) {
				if(len < 16)
					input += c;
				errMsg = "";
			}
			repaint();
		}
	}

public:
	XSession(int fontSize) {
		theme.setFont(theme.basic.fontName, fontSize);
		passwordMode = false;
		logoUser = graph_image_new("/usr/system/icons/ewok.png");
		logoPasswd = graph_image_new("/usr/system/icons/storm.png");
	}

	~XSession() {
		if(logoUser != NULL)
			graph_free(logoUser);
		if(logoPasswd != NULL)
			graph_free(logoPasswd);
	}
};

int main(int argc, char* argv[]) {
	if(argc > 1) {
		//no login check
		session_info_t info;
		if(session_get_by_name(argv[1], &info) == 0) {
			run_xinit(&info);
			return 0;
		}
	}

	X x;
	XSession xwin(X::hidpiSize(16));
	xwin.open(&x, -1, 0, 0, 0, 0, "XSessioin", XWIN_STYLE_NO_FRAME | XWIN_STYLE_SYSTOP | XWIN_STYLE_NO_BG_EFFECT);
	xwin.max();
	xwin.callXIM();

	x.run(NULL);
	return 0;
}
