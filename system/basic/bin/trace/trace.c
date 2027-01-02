/*
 * trace - control the EwokOS tracefs view at /sys/kernel/tracing.
 *
 * The kernel ring is exposed as standard tracefs-style files by tracefsd.
 * This tool is a convenience wrapper around those files:
 *   info     read tracing_on / events/sched/enable / tracer / buffer_size_kb
 *   start    stop, clear, configure sched events, tracing_on=1
 *   stop     tracing_on=0
 *   clear    echo into trace (clears the tracefs snapshot/ring)
 *   dump     read trace (includes header) to stdout or a file
 *   record   clear, capture for N seconds, stop, save trace to a file
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <sys/stat.h>
#include <ewoksys/trace.h>

#define TRACE_ROOT "/sys/kernel/tracing"
#define TRACE_DEBUGFS_ROOT "/sys/kernel/debug/tracing"
#define TRACE_DEFAULT_FILE "/tmp/trace.txt"
#define TRACE_DEFAULT_SECONDS 3

static const char* _trace_root;

/* Prefer the canonical tracefs mount, then the classic debugfs trace path. */
static const char* trace_root(void) {
	if (_trace_root != NULL)
		return _trace_root;
	static const char* const candidates[] = { TRACE_ROOT, TRACE_DEBUGFS_ROOT };
	for (uint32_t i = 0; i < sizeof(candidates) / sizeof(candidates[0]); i++) {
		char path[256];
		snprintf(path, sizeof(path), "%s/tracing_on", candidates[i]);
		int fd = open(path, O_RDONLY);
		if (fd >= 0) {
			close(fd);
			_trace_root = candidates[i];
			return _trace_root;
		}
	}
	_trace_root = TRACE_ROOT;
	return _trace_root;
}

static int write_all(int fd, const char* data, size_t len) {
	while (len > 0) {
		ssize_t n = write(fd, data, len);
		if (n <= 0)
			return -1;
		data += n;
		len -= (size_t)n;
	}
	return 0;
}

static int tracefs_path(char* out, size_t cap, const char* name) {
	int n = snprintf(out, cap, "%s/%s", trace_root(), name);
	return n > 0 && (size_t)n < cap ? 0 : -1;
}

/* Read a small control file, stripping trailing whitespace. */
static int tracefs_read(const char* name, char* buf, int cap) {
	char path[256];
	if (cap <= 0 || tracefs_path(path, sizeof(path), name) != 0)
		return -1;
	int fd = open(path, O_RDONLY);
	if (fd < 0)
		return -1;
	int n = (int)read(fd, buf, (size_t)cap - 1U);
	close(fd);
	if (n < 0)
		return -1;
	while (n > 0 && (buf[n - 1] == '\n' || buf[n - 1] == '\r' ||
			buf[n - 1] == ' ' || buf[n - 1] == '\t'))
		n--;
	buf[n] = 0;
	return n;
}

static int tracefs_write(const char* name, const char* value) {
	char path[256];
	if (tracefs_path(path, sizeof(path), name) != 0)
		return -1;
	int fd = open(path, O_WRONLY);
	if (fd < 0)
		return -1;
	int r = write_all(fd, value, strlen(value));
	int cr = close(fd);
	if (r != 0 || cr != 0)
		return -1;
	return 0;
}

static int tracefs_exists(void) {
	char buf[16];
	return tracefs_read("tracing_on", buf, sizeof(buf)) >= 0;
}

static void usage(void) {
	printf("usage: trace <command> [args]\n"
	       "  info                  show tracefs state\n"
	       "  start [all|user|sched] enable tracing (sched events on for all/sched)\n"
	       "  stop                  echo 0 > %s/tracing_on\n"
	       "  clear                 echo > %s/trace\n"
	       "  dump [file]           copy trace snapshot (ftrace text) to file/stdout\n"
	       "  record [sec] [file]   clear, capture, stop and save\n"
	       "                        (default: %u s, %s)\n",
	       TRACE_ROOT, TRACE_ROOT, (unsigned)TRACE_DEFAULT_SECONDS,
	       TRACE_DEFAULT_FILE);
}

static int cmd_info(void) {
	char on[32], sched[32], tracer[64], buf[64];
	if (!tracefs_exists()) {
		fprintf(stderr, "trace: %s is not mounted (start /drivers/tracefsd)\n", trace_root());
		return 1;
	}
	if (tracefs_read("tracing_on", on, sizeof(on)) < 0 ||
	    tracefs_read("events/sched/enable", sched, sizeof(sched)) < 0 ||
	    tracefs_read("current_tracer", tracer, sizeof(tracer)) < 0 ||
	    tracefs_read("buffer_size_kb", buf, sizeof(buf)) < 0) {
		fprintf(stderr, "trace: cannot read tracefs control files\n");
		return 1;
	}
	char path[256];
	struct stat st;
	long tsize = -1;
	if (tracefs_path(path, sizeof(path), "trace") == 0 && stat(path, &st) == 0)
		tsize = (long)st.st_size;
	printf("tracefs=%s\n", trace_root());
	printf("tracing_on=%s sched_events=%s tracer=%s\n", on, sched, tracer);
	printf("buffer_size_kb=%s trace_bytes=%ld\n", buf, tsize);
	return 0;
}

static int cmd_start(const char* mode) {
	if (!tracefs_exists()) {
		fprintf(stderr, "trace: %s is not mounted (start /drivers/tracefsd)\n", trace_root());
		return 1;
	}
	int use_sched = 1;
	if (mode != NULL) {
		if (strcmp(mode, "user") == 0)
			use_sched = 0;
		else if (strcmp(mode, "all") == 0 || strcmp(mode, "sched") == 0)
			use_sched = 1;
		else {
			fprintf(stderr, "trace: invalid mode '%s' (use all, user or sched)\n", mode);
			return 1;
		}
	}
	char on[32];
	if (tracefs_read("tracing_on", on, sizeof(on)) >= 0 && strcmp(on, "0") != 0) {
		fprintf(stderr, "trace: capture already active; stop it first\n");
		return 1;
	}
	if (tracefs_write("tracing_on", "0\n") != 0 ||
	    tracefs_write("trace", "0\n") != 0 ||
	    tracefs_write("events/sched/enable", use_sched ? "1\n" : "0\n") != 0 ||
	    tracefs_write("tracing_on", "1\n") != 0) {
		fprintf(stderr, "trace: failed to configure tracefs\n");
		return 1;
	}
	printf("trace: capture started (sched events %s; user markers allowed while tracing_on=1)\n",
		use_sched ? "on" : "off");
	return 0;
}

static int cmd_stop(void) {
	if (tracefs_write("tracing_on", "0\n") != 0) {
		fprintf(stderr, "trace: stop failed (is %s mounted?)\n", trace_root());
		return 1;
	}
	return 0;
}

static int cmd_clear(void) {
	if (tracefs_write("trace", "0\n") != 0) {
		fprintf(stderr, "trace: clear failed (is %s mounted?)\n", trace_root());
		return 1;
	}
	return 0;
}

static int copy_trace(int outfd, int announce, const char* path) {
	char inpath[256];
	if (tracefs_path(inpath, sizeof(inpath), "trace") != 0)
		return -1;
	int in = open(inpath, O_RDONLY);
	if (in < 0)
		return -1;
	char buf[16384];
	ssize_t n;
	int r = 0;
	while ((n = read(in, buf, sizeof(buf))) > 0) {
		if (write_all(outfd, buf, (size_t)n) != 0) {
			r = -1;
			break;
		}
	}
	if (n < 0)
		r = -1;
	close(in);
	if (r == 0 && announce && path != NULL)
		printf("trace: saved %s\n", path);
	return r;
}

static int cmd_dump(const char* path) {
	if (!tracefs_exists()) {
		fprintf(stderr, "trace: %s is not mounted (start /drivers/tracefsd)\n", trace_root());
		return 1;
	}
	if (path == NULL)
		return copy_trace(STDOUT_FILENO, 0, NULL) == 0 ? 0 : 1;
	int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
	if (fd < 0) {
		fprintf(stderr, "trace: cannot open %s\n", path);
		return 1;
	}
	int r = copy_trace(fd, 1, path);
	if (close(fd) != 0)
		r = -1;
	if (r != 0)
		fprintf(stderr, "trace: dump failed\n");
	return r == 0 ? 0 : 1;
}

static int cmd_record(int seconds, const char* path) {
	if (!tracefs_exists()) {
		fprintf(stderr, "trace: %s is not mounted (start /drivers/tracefsd)\n", trace_root());
		return 1;
	}
	if (path == NULL)
		path = TRACE_DEFAULT_FILE;
	if (seconds < 0)
		seconds = 0;
	if (tracefs_write("tracing_on", "0\n") != 0 ||
	    tracefs_write("trace", "0\n") != 0 ||
	    tracefs_write("events/sched/enable", "1\n") != 0 ||
	    tracefs_write("tracing_on", "1\n") != 0) {
		fprintf(stderr, "trace: failed to start capture\n");
		return 1;
	}
	(void)trace_begin("trace.record");
	for (int i = 0; i < seconds * 10; i++)
		(void)usleep(100000);
	(void)trace_end();
	if (tracefs_write("tracing_on", "0\n") != 0) {
		fprintf(stderr, "trace: failed to stop capture\n");
		return 1;
	}
	int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
	if (fd < 0) {
		fprintf(stderr, "trace: cannot open %s\n", path);
		return 1;
	}
	int r = copy_trace(fd, 0, NULL);
	if (close(fd) != 0 || r != 0) {
		fprintf(stderr, "trace: dump failed\n");
		return 1;
	}
	printf("trace: recorded %d s to %s\n", seconds, path);
	return 0;
}

int main(int argc, char** argv) {
	if (argc < 2 || strcmp(argv[1], "-h") == 0 || strcmp(argv[1], "--help") == 0) {
		usage();
		return argc < 2 ? 1 : 0;
	}
	const char* cmd = argv[1];
	if (strcmp(cmd, "info") == 0 || strcmp(cmd, "status") == 0)
		return cmd_info();
	if (strcmp(cmd, "start") == 0)
		return cmd_start(argc > 2 ? argv[2] : "all");
	if (strcmp(cmd, "stop") == 0)
		return cmd_stop();
	if (strcmp(cmd, "clear") == 0)
		return cmd_clear();
	if (strcmp(cmd, "dump") == 0)
		return cmd_dump(argc > 2 ? argv[2] : NULL);
	if (strcmp(cmd, "record") == 0) {
		int seconds = TRACE_DEFAULT_SECONDS;
		if (argc > 2)
			seconds = atoi(argv[2]);
		return cmd_record(seconds, argc > 3 ? argv[3] : NULL);
	}
	fprintf(stderr, "trace: unknown command '%s'\n", cmd);
	usage();
	return 1;
}
