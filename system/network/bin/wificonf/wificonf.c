/*
 * wificonf.c - curses-based terminal Wi-Fi manager for EwokOS.
 *
 * Terminal counterpart of the xwifi desktop app: it drives the wlan
 * driver through the same /dev/wl0 dev_cmd protocol (scan / list /
 * state / connect) and asks netd (/dev/net0 "ip") for the DHCP address,
 * so it works with every wlan backend (brcm, iwlm, wcn).
 *
 * Rendering uses libcurses. Input is NOT curses getch(): EwokOS console
 * read() blocks whenever the input buffer is empty regardless of VMIN,
 * so nodelay getch() would hang the UI loop. Instead we poll() stdin and
 * read raw bytes ourselves (same approach as vim), translating the few
 * escape sequences we need by hand.
 *
 * Scan cadence follows the xwifi lesson: one scan kick at startup plus
 * manual Ctrl-R rescans only. The driver already auto-rescans while
 * disconnected; periodic "scan" commands from here would pin its worker
 * at 100% CPU. State is polled every 500ms, the list every 2s - both are
 * cheap in-driver struct reads.
 */
#include <curses.h>
#include <tinyjson/tinyjson.h>
#include <ewoksys/vdevice.h>
#include <ewoksys/kernel_tic.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdbool.h>
#include <ctype.h>
#include <unistd.h>
#include <poll.h>
#include <signal.h>
#include <sys/ioctl.h>

#define WLAN_DEV   "/dev/wl0"
#define NET_DEV    "/dev/net0"
#define MAX_ITEMS  64
#define PASS_MAX   63

typedef struct {
	char ssid[33];
	char bssid[18];
	char auth[16];
	char cipher[8];
	int rssi;
	int channel;
	bool connected;
} wifi_item_t;

static wifi_item_t items[MAX_ITEMS];
static int item_num;
static int sel;                 /* selected row */
static int top;                 /* first visible row (scroll offset) */

static char pass[PASS_MAX + 1];
static int pass_len;

/* polled wlan state */
static char wlan_state[16] = "unknown";
static char wlan_ssid[33];
static char wlan_mac[18];
static char wlan_bssid[18];
static char wlan_auth[16];
static char wlan_cipher[8];
static char wlan_ip[16];
static int wlan_channel;
static int wlan_rssi;
static bool wlan_dev_ok;

static char status_msg[128];    /* last operation feedback */
static char last_result[160];   /* last connect outcome, kept until exit */
static char connecting_ssid[33];/* manual connect in flight */
static uint64_t connect_start_ms;

static volatile sig_atomic_t quit_flag;
static bool dirty = true;

static void on_signal(int sig) {
	(void)sig;
	quit_flag = 1;
}

/* ---------------- wlan driver protocol (same as xwifi) ---------------- */

static int rssi_level(int rssi) {
	if(rssi == 0)
		return 0;
	if(rssi >= -50)
		return 4;
	if(rssi >= -60)
		return 3;
	if(rssi >= -70)
		return 2;
	return 1;
}

static bool mac_equals(const char* a, const char* b) {
	if(a[0] == 0 || b[0] == 0)
		return false;
	return strcasecmp(a, b) == 0;
}

/* the wlan driver never knows its own ip (netd/dhcp owns it): ask netd
   and pick the interface whose mac matches the wlan mac */
static void query_wlan_ip(char* out, int out_len) {
	out[0] = 0;
	if(wlan_mac[0] == 0)
		return;

	char* ret = dev_cmd(NET_DEV, "ip");
	if(ret == NULL)
		return;
	json_var_t* arr = json_parse_str(ret);
	free(ret);
	if(arr == NULL)
		return;

	uint32_t num = json_var_array_size(arr);
	for(uint32_t i = 0; i < num; i++) {
		json_var_t* it = json_var_array_get_var(arr, i);
		if(it == NULL)
			continue;
		if(mac_equals(json_get_str_def(it, "mac", ""), wlan_mac)) {
			snprintf(out, out_len, "%s", json_get_str_def(it, "ip", ""));
			break;
		}
	}
	json_var_unref(arr);
}

/* the panel only ever shows four states, like xwifi: idle/disconnected
   means the driver is auto-scanning; connected without an ip yet means
   DHCP is still running */
static const char* shown_state(void) {
	if(strcmp(wlan_state, "connecting") == 0)
		return "connecting";
	if(strcmp(wlan_state, "connected") == 0)
		return wlan_ip[0] ? "connected" : "getting ip";
	return "scanning";
}

static void track_connect_result(void) {
	if(connecting_ssid[0] == 0)
		return;

	if(strcmp(wlan_state, "connected") == 0 &&
			strcmp(wlan_ssid, connecting_ssid) == 0) {
		if(wlan_ip[0]) {
			snprintf(last_result, sizeof(last_result),
					"connected: %s (%s)", wlan_ssid, wlan_ip);
			connecting_ssid[0] = 0;
		}
		else {
			snprintf(last_result, sizeof(last_result),
					"connected: %s, getting ip...", wlan_ssid);
		}
		return;
	}

	/* back to idle/scanning without a link: the attempt failed. Give the
	   driver a grace period - state may pass through idle mid-handshake. */
	if(strcmp(wlan_state, "idle") == 0 ||
			strcmp(wlan_state, "scanning") == 0 ||
			strcmp(wlan_state, "disconnected") == 0 ||
			strcmp(wlan_state, "unknown") == 0) {
		if(kernel_tic_ms(0) - connect_start_ms > 5000) {
			snprintf(last_result, sizeof(last_result),
					"failed: %s", connecting_ssid);
			connecting_ssid[0] = 0;
		}
	}
}

static void refresh_state(void) {
	char* ret = dev_cmd(WLAN_DEV, "state");
	if(ret == NULL) {
		wlan_dev_ok = false;
		dirty = true;
		return;
	}
	wlan_dev_ok = true;

	json_var_t* obj = json_parse_str(ret);
	free(ret);
	if(obj == NULL)
		return;

	snprintf(wlan_state, sizeof(wlan_state), "%s",
			json_get_str_def(obj, "state", "unknown"));
	snprintf(wlan_ssid, sizeof(wlan_ssid), "%s",
			json_get_str_def(obj, "ssid", ""));
	snprintf(wlan_mac, sizeof(wlan_mac), "%s",
			json_get_str_def(obj, "mac", ""));
	snprintf(wlan_bssid, sizeof(wlan_bssid), "%s",
			json_get_str_def(obj, "bssid", ""));
	snprintf(wlan_auth, sizeof(wlan_auth), "%s",
			json_get_str_def(obj, "auth", ""));
	snprintf(wlan_cipher, sizeof(wlan_cipher), "%s",
			json_get_str_def(obj, "cipher", ""));
	wlan_channel = json_get_int_def(obj, "channel", 0);
	wlan_rssi = json_get_int_def(obj, "rssi", 0);
	snprintf(wlan_ip, sizeof(wlan_ip), "%s",
			json_get_str_def(obj, "ip", ""));
	if(wlan_ip[0] == 0)
		query_wlan_ip(wlan_ip, sizeof(wlan_ip));
	json_var_unref(obj);

	track_connect_result();
	dirty = true;
}

static void refresh_list(void) {
	char* ret = dev_cmd(WLAN_DEV, "list");
	if(ret == NULL)
		return;
	json_var_t* arr = json_parse_str(ret);
	free(ret);
	if(arr == NULL)
		return;

	/* parse this poll's results, dedup by ssid keeping the strongest AP */
	wifi_item_t incoming[MAX_ITEMS];
	int incoming_num = 0;
	uint32_t num = json_var_array_size(arr);

	for(uint32_t i = 0; i < num; i++) {
		json_var_t* it = json_var_array_get_var(arr, i);
		if(it == NULL)
			continue;

		wifi_item_t wifi;
		memset(&wifi, 0, sizeof(wifi));
		snprintf(wifi.ssid, sizeof(wifi.ssid), "%s",
				json_get_str_def(it, "ssid", ""));
		snprintf(wifi.bssid, sizeof(wifi.bssid), "%s",
				json_get_str_def(it, "bssid", ""));
		snprintf(wifi.auth, sizeof(wifi.auth), "%s",
				json_get_str_def(it, "auth", ""));
		snprintf(wifi.cipher, sizeof(wifi.cipher), "%s",
				json_get_str_def(it, "cipher", ""));
		wifi.rssi = json_get_int_def(it, "rssi", 0);
		wifi.channel = json_get_int_def(it, "channel", 0);
		wifi.connected = json_get_bool_def(it, "selected", false);
		if(wifi.ssid[0] == 0)
			continue;

		int existed = -1;
		for(int j = 0; j < incoming_num; j++) {
			if(strcmp(incoming[j].ssid, wifi.ssid) == 0) {
				existed = j;
				break;
			}
		}
		if(existed >= 0) {
			/* same ssid: keep the strongest AP only; the connected mark
			   belongs to the ssid, never lose it to a stronger sibling */
			bool connected = incoming[existed].connected || wifi.connected;
			if(wifi.rssi > incoming[existed].rssi)
				incoming[existed] = wifi;
			incoming[existed].connected = connected;
		}
		else if(incoming_num < MAX_ITEMS) {
			incoming[incoming_num++] = wifi;
		}
	}
	json_var_unref(arr);

	/* merge into the in-memory cache: known ssids are updated, new ones
	   appended, entries missing from this response are kept as-is. The
	   driver's scan cache is empty while a connect runs, so without this
	   the list would blank out exactly when the user is watching it. */
	for(int i = 0; i < incoming_num; i++) {
		int slot = -1;
		for(int j = 0; j < item_num; j++) {
			if(strcmp(items[j].ssid, incoming[i].ssid) == 0) {
				slot = j;
				break;
			}
		}
		if(slot >= 0)
			items[slot] = incoming[i];
		else if(item_num < MAX_ITEMS)
			items[item_num++] = incoming[i];
	}

	/* the connected mark follows the polled wlan state, not the driver
	   list (which may not contain the active AP at all) */
	for(int j = 0; j < item_num; j++) {
		items[j].connected = (wlan_ssid[0] != 0 &&
				strcmp(items[j].ssid, wlan_ssid) == 0 &&
				(strcmp(wlan_state, "connected") == 0 ||
				 strcmp(wlan_state, "connecting") == 0));
	}

	if(sel >= item_num)
		sel = item_num > 0 ? item_num - 1 : 0;
	dirty = true;
}

static void trigger_scan(void) {
	char* ret = dev_cmd(WLAN_DEV, "scan");
	snprintf(status_msg, sizeof(status_msg), "%s",
			ret != NULL ? ret : "scan: wlan device not available");
	if(ret != NULL)
		free(ret);
	dirty = true;
}

static void do_connect(void) {
	if(item_num == 0 || sel < 0 || sel >= item_num) {
		snprintf(status_msg, sizeof(status_msg), "no network selected");
		dirty = true;
		return;
	}
	if(pass_len == 0) {
		snprintf(status_msg, sizeof(status_msg),
				"enter password first (8-63 chars)");
		dirty = true;
		return;
	}

	const wifi_item_t* item = &items[sel];
	char cmd[128];
	snprintf(cmd, sizeof(cmd), "connect %s %s", item->ssid, pass);
	char* ret = dev_cmd(WLAN_DEV, cmd);
	snprintf(status_msg, sizeof(status_msg), "%s",
			ret != NULL ? ret : "connect: wlan device not available");
	if(ret != NULL)
		free(ret);

	snprintf(connecting_ssid, sizeof(connecting_ssid), "%s", item->ssid);
	connect_start_ms = kernel_tic_ms(0);
	snprintf(last_result, sizeof(last_result),
			"connecting: %s ...", item->ssid);
	dirty = true;
}

/* ---------------- drawing ---------------- */

static void draw_line(int row, int attr, const char* s) {
	if(row < 0 || row >= LINES)
		return;
	move(row, 0);
	clrtoeol();
	if(attr)
		attron(attr);
	addnstr(s, COLS - 1);
	if(attr)
		attroff(attr);
}

static void draw(void) {
	int rows, cols;
	getmaxyx(stdscr, rows, cols);

	erase();
	if(rows < 12 || cols < 40) {
		draw_line(0, A_BOLD, "wificonf: terminal too small (need 40x12)");
		refresh();
		return;
	}

	int help_row = rows - 1;
	int status_row = rows - 2;
	int pass_row = rows - 3;
	int info_row = rows - 8;      /* 5 info rows: rows-8 .. rows-4 */
	int sep_row = rows - 9;
	int list_rows = sep_row - 2;  /* list area: rows 2 .. sep_row-1 */

	/* header */
	char line[256];
	snprintf(line, sizeof(line), " wificonf  Wi-Fi: %s%s",
			wlan_dev_ok ? shown_state() : "no wlan device",
			wlan_dev_ok ? "" : " (/dev/wl0)");
	draw_line(0, A_BOLD, line);
	snprintf(line, sizeof(line), "  SSID                             SIG  AUTH     CH   [%d/%d]",
			item_num > 0 ? sel + 1 : 0, item_num);
	draw_line(1, A_UNDERLINE, line);

	/* keep the selection visible */
	if(list_rows > 0) {
		if(sel < top)
			top = sel;
		if(sel >= top + list_rows)
			top = sel - list_rows + 1;
		if(top > item_num - list_rows)
			top = item_num - list_rows;
		if(top < 0)
			top = 0;
	}

	if(item_num == 0) {
		draw_line(2, 0, wlan_dev_ok ?
				"  no Wi-Fi found, press Ctrl-R to rescan" :
				"  wlan driver not running");
	}
	for(int i = 0; i < list_rows && (top + i) < item_num; i++) {
		const wifi_item_t* item = &items[top + i];
		int level = rssi_level(item->rssi);
		char bars[5];
		for(int b = 0; b < 4; b++)
			bars[b] = b < level ? '#' : '.';
		bars[4] = 0;

		snprintf(line, sizeof(line), "%c %-32.32s %s %-8.8s %3d",
				item->connected ? '*' : ' ',
				item->ssid, bars,
				item->auth[0] ? item->auth : "open",
				item->channel);

		int row = 2 + i;
		move(row, 0);
		if(top + i == sel) {
			attron(A_REVERSE);
			clrtoeol();
			addnstr(line, cols - 1);
			attroff(A_REVERSE);
		}
		else {
			clrtoeol();
			addnstr(line, cols - 1);
		}
	}

	/* separator + info panel */
	int sep_len = cols - 1;
	if(sep_len > (int)sizeof(line) - 1)
		sep_len = (int)sizeof(line) - 1;
	memset(line, '-', sep_len);
	line[sep_len] = 0;
	draw_line(sep_row, 0, line);

	snprintf(line, sizeof(line), " state: %-12s ip: %s",
			wlan_dev_ok ? shown_state() : "-", wlan_ip);
	draw_line(info_row, 0, line);
	snprintf(line, sizeof(line), " ssid: %-33s bssid: %s",
			wlan_ssid, wlan_bssid);
	draw_line(info_row + 1, 0, line);
	snprintf(line, sizeof(line), " mac: %-18s ch: %d  rssi: %d dBm",
			wlan_mac, wlan_channel, wlan_rssi);
	draw_line(info_row + 2, 0, line);
	snprintf(line, sizeof(line), " auth: %-14s cipher: %s",
			wlan_auth, wlan_cipher);
	draw_line(info_row + 3, 0, line);
	snprintf(line, sizeof(line), " result: %s", last_result);
	draw_line(info_row + 4, A_BOLD, line);

	/* password input */
	char masked[PASS_MAX + 1];
	memset(masked, '*', pass_len);
	masked[pass_len] = 0;
	snprintf(line, sizeof(line), "Password: %s", masked);
	draw_line(pass_row, 0, line);

	draw_line(status_row, 0, status_msg);
	draw_line(help_row, A_REVERSE,
			" Up/Dn:select  Enter:connect  ^R:rescan  ^U:clear  q/ESC:quit ");

	/* hide the cursor while painting: EwokOS consoles flush mid-frame,
	   a visible cursor would be seen jumping around during the redraw */
	curs_set(0);
	refresh();
	/* park the cursor at the end of the password field */
	move(pass_row, 10 + pass_len);
	curs_set(1);
	refresh();
}

/* ---------------- input ---------------- */

/* poll-gated raw key reader. Returns a curses KEY_* code for arrows,
   the raw byte otherwise, -1 on timeout (loop tick), -2 to ignore. */
static int read_key(void) {
	struct pollfd pfd;
	pfd.fd = 0;
	pfd.events = POLLIN;
	pfd.revents = 0;
	if(poll(&pfd, 1, 50) <= 0)
		return -1;
	/* stdin gone (ssh pipe closed): quit instead of spinning */
	if(pfd.revents & (POLLHUP | POLLERR | POLLNVAL))
		return -3;

	unsigned char c;
	ssize_t n = read(0, &c, 1);
	if(n == 0)
		return -3;
	if(n != 1)
		return -1;

	/* EwokOS GUI consoles deliver arrows as single bytes (keydef.h:
	   up=5 down=24 left=19 right=4); telnet/ssh sends VT100 sequences */
	switch(c) {
	case 5:   return KEY_UP;
	case 24:  return KEY_DOWN;
	case 19:  return KEY_LEFT;
	case 4:   return KEY_RIGHT;
	case 0xF0: return KEY_HOME;
	case 0xF1: return KEY_END;
	default: break;
	}
	if(c != 0x1b)
		return c;

	/* ESC: a sequence follows within a few ms, a lone ESC quits */
	if(poll(&pfd, 1, 60) <= 0)
		return 0x1b;
	if(read(0, &c, 1) != 1)
		return 0x1b;
	if(c != '[' && c != 'O')
		return 0x1b;
	if(poll(&pfd, 1, 60) <= 0)
		return 0x1b;
	if(read(0, &c, 1) != 1)
		return 0x1b;

	switch(c) {
	case 'A': return KEY_UP;
	case 'B': return KEY_DOWN;
	case 'C': return KEY_RIGHT;
	case 'D': return KEY_LEFT;
	case 'H': return KEY_HOME;
	case 'F': return KEY_END;
	default: break;
	}
	/* CSI number sequences (PgUp/PgDn/...): drain until '~', ignore */
	if(c >= '0' && c <= '9') {
		while(poll(&pfd, 1, 60) > 0) {
			if(read(0, &c, 1) != 1)
				break;
			if(c == '~')
				break;
		}
	}
	return -2;
}

static void handle_key(int k) {
	switch(k) {
	case KEY_UP:
		if(sel > 0)
			sel--;
		dirty = true;
		break;
	case KEY_DOWN:
		if(sel < item_num - 1)
			sel++;
		dirty = true;
		break;
	case KEY_HOME:
		sel = 0;
		dirty = true;
		break;
	case KEY_END:
		sel = item_num > 0 ? item_num - 1 : 0;
		dirty = true;
		break;
	case '\r':
	case '\n':
		do_connect();
		break;
	case 0x12: /* Ctrl-R: manual rescan */
		trigger_scan();
		break;
	case 0x15: /* Ctrl-U: clear password */
		pass_len = 0;
		pass[0] = 0;
		dirty = true;
		break;
	case 0x7f:
	case 0x08:
		if(pass_len > 0)
			pass[--pass_len] = 0;
		dirty = true;
		break;
	case 'q':
	case 0x1b:
		quit_flag = 1;
		break;
	default:
		/* printable bytes go to the password field (xwifi keeps the
		   password edit focused at all times) */
		if(k >= 0x20 && k < 0x7f && pass_len < PASS_MAX) {
			pass[pass_len++] = (char)k;
			pass[pass_len] = 0;
			dirty = true;
		}
		break;
	}
}

static void check_resize(void) {
	struct winsize ws;
	memset(&ws, 0, sizeof(ws));
	if(ioctl(0, TIOCGWINSZ, &ws) != 0)
		return;
	if(ws.ws_row > 0 && ws.ws_col > 0 &&
			(ws.ws_row != LINES || ws.ws_col != COLS)) {
		resizeterm(ws.ws_row, ws.ws_col);
		clearok(stdscr, TRUE);
		dirty = true;
	}
}

/* ---------------- main ---------------- */

int main(int argc, char** argv) {
	(void)argc;
	(void)argv;

	/* the EwokOS shell does not export TERM; the compiled-in xterm
	   entry matches what consoled/xterm (gterminal) understand */
	const char* term = getenv("TERM");
	if(term == NULL || term[0] == 0)
		setenv("TERM", "xterm", 1);

	if(initscr() == NULL) {
		fprintf(stderr, "wificonf: terminal init failed (TERM=%s)\n",
				getenv("TERM"));
		return 1;
	}
	cbreak();
	noecho();
	curs_set(0);

	signal(SIGINT, on_signal);
	signal(SIGTERM, on_signal);

	/* one scan kick at startup; the driver auto-rescans while
	   disconnected, Ctrl-R rescans on demand */
	trigger_scan();
	refresh_state();
	refresh_list();

	uint64_t next_state = 0;
	uint64_t next_list = 0;
	while(!quit_flag) {
		uint64_t now = kernel_tic_ms(0);
		if(now >= next_state) {
			refresh_state();
			check_resize();
			next_state = now + 500;
		}
		if(now >= next_list) {
			refresh_list();
			next_list = now + 2000;
		}
		if(dirty) {
			draw();
			dirty = false;
		}
		int k = read_key();
		if(k == -3)
			quit_flag = 1;      /* stdin closed (ssh session gone) */
		else if(k >= 0)
			handle_key(k);
	}

	endwin();

	/* leave the final connection result on the shell screen */
	if(last_result[0])
		printf("wificonf: %s\n", last_result);
	printf("wificonf: wlan %s", wlan_dev_ok ? shown_state() : "unavailable");
	if(wlan_ssid[0])
		printf(", ssid: %s", wlan_ssid);
	if(wlan_ip[0])
		printf(", ip: %s", wlan_ip);
	printf("\n");
	return 0;
}
