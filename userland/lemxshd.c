/*
 * The PC's hand in the system, over /dev/lemxusb (bsd/dev/lemxusb.c; on the PC tools/w), and the system's log: started by lemx_keybagd.
 * A command is a line; an answer is pieces, each a 32-bit length and that many bytes, length 0 at the end.
 *   ls PATH | get PATH | put SIZE MODE PATH (then the bytes) | rm PATH | mkdir PATH | run PATH ARGUMENTS... | kill PID SIGNAL
 * lemxshd --log: every program's os_log, as diagnosticd passes it on, to /dev/lemxlog. Started from the long-lived keybagd: what is started
 * from keybagd --init has no way to launchd's services once that is over.
 */
#include <dirent.h>
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#include <Block.h>
#include <dispatch/dispatch.h>

extern int lemx_execv(const char *path, char *const *argv) __asm__("_execv");
extern int lemx_fork(void) __asm__("_fork");

static int usb;
#define WANTED  "/private/var/root/.lemxlog"    /* there: the log is wanted (command: log on, log off); it costs time */
static void
piece(const void *p, uint32_t n)
{
	static uint8_t b[4100];

	memcpy(b, &n, 4);
	memcpy(b + 4, p, n);
	write(usb, b, n + 4);
}
static void
say(const char *format, ...)
{
	char t[1200];
	va_list a;

	va_start(a, format);
	int n = vsnprintf(t, sizeof(t), format, a);
	va_end(a);
	if (n > 0) {
		piece(t, n < (int)sizeof(t) ? n : (int)sizeof(t) - 1);
	}
}

static uint8_t in[1024];
static int in_n, in_at;
static int
next(void)
{
	if (in_at == in_n) {
		in_at = 0;
		in_n = (int)read(usb, in, sizeof(in));
		if (in_n <= 0) {
			in_n = 0;
			sleep(1);
			return -1;
		}
	}
	return in[in_at++];
}

static void
ls(const char *path)
{
	struct stat s;
	struct dirent *e;
	char p[1200];

	if (lstat(path, &s) != 0) {
		say("%s: %s\n", path, strerror(errno));
		return;
	}
	DIR *d = S_ISDIR(s.st_mode) ? opendir(path) : NULL;
	if (d == NULL) {
		say("%o %d:%d %lld %s\n", s.st_mode, s.st_uid, s.st_gid, (long long)s.st_size, path);
		return;
	}
	while ((e = readdir(d)) != NULL) {
		snprintf(p, sizeof(p), "%s/%s", path, e->d_name);
		if (lstat(p, &s) == 0) {
			say("%06o %4d:%-4d %10lld %ld %s\n", s.st_mode, s.st_uid, s.st_gid, (long long)s.st_size, (long)s.st_mtime, e->d_name);
		}
	}
	closedir(d);
}

static void
get(const char *path)
{
	static uint8_t b[4096];
	int f = open(path, O_RDONLY | O_NONBLOCK);
	ssize_t n;

	if (f < 0) {
		say("%s: %s\n", path, strerror(errno));
		return;
	}
	while ((n = read(f, b, sizeof(b))) > 0) {
		piece(b, (uint32_t)n);
	}
	close(f);
}

static void
put(char *arg)
{
	char *path;
	long size = strtol(arg, &path, 10);
	int mode = (int)strtol(path, &path, 8), bad = 0;
	char temp[1100];
	static uint8_t b[1024];
	int n = 0;

	while (*path == ' ') {
		path++;
	}
	snprintf(temp, sizeof(temp), "%s.new", path);
	int f = open(temp, O_WRONLY | O_CREAT | O_TRUNC, 0600);
	if (f < 0) {
		bad = errno;
	}
	for (long i = 0; i < size; i++) {
		int c = next();
		if (c < 0) {
			bad = EIO;
			break;
		}
		b[n++] = (uint8_t)c;
		if (n == sizeof(b) || i == size - 1) {
			if (!bad && write(f, b, n) != n) {
				bad = errno;
			}
			n = 0;
		}
	}
	if (f >= 0) {
		fchmod(f, (mode_t)mode);
		close(f);
		if (!bad && rename(temp, path) != 0) {
			bad = errno;
		}
	}
	say("%s: %s\n", path, bad ? strerror(bad) : "written");
}

static void
run(char *arg)
{
	char *v[32];
	int n = 0, p[2], status = 0, r;
	pid_t pid;
	static uint8_t b[4096];
	ssize_t got;

	for (char *t = strtok(arg, " "); t != NULL && n < 31; t = strtok(NULL, " ")) {
		v[n++] = t;
	}
	v[n] = NULL;
	if (n == 0 || pipe(p) != 0) {
		return;
	}
	pid = lemx_fork();
	if (pid == 0) {
		dup2(p[1], 1);
		dup2(p[1], 2);
		close(p[0]);
		close(p[1]);
		lemx_execv(v[0], v);
		dprintf(1, "%s: %s\n", v[0], strerror(errno));
		_exit(127);
	}
	r = pid < 0 ? errno : 0;
	close(p[1]);
	if (r != 0) {
		say("%s: %s\n", v[0], strerror(r));
	} else {
		while ((got = read(p[0], b, sizeof(b))) > 0) {
			piece(b, (uint32_t)got);
		}
		waitpid(pid, &status, 0);
		if (status != 0) {
			say("(status 0x%x)\n", status);
		}
	}
	close(p[0]);
}

/* --- the log: libsystem_trace's stream, as Apple's own `log stream` has it (LoggingSupport) --------------------------------- */
struct entry {                                  /* os_activity_stream_entry_s, with a log message in it */
	uint32_t type;
	int32_t pid;
	uint64_t proc_id;
	const uint8_t *proc_uuid;
	const char *proc_path;
	uint64_t activity, parent;
	struct {
		uint64_t trace, timestamp, thread;
		const uint8_t *image_uuid;
		const char *image_path;
		struct timeval at;
		struct timezone zone;
		uint32_t offset, more;
		const char *format;
		const uint8_t *buffer;
		uint32_t buffer_size;
		const uint8_t *priv;
		uint32_t priv_size;
		const char *subsystem, *category;
	} m;
};
typedef bool (^stream_block)(struct entry *e, int error);

static void
stream(void)
{
	int out = open("/dev/lemxlog", O_WRONLY);
	void *l = dlopen("/System/Library/PrivateFrameworks/LoggingSupport.framework/LoggingSupport", RTLD_NOW);
	void *(*for_pid)(int, uint32_t, stream_block) = l ? (void *(*)(int, uint32_t, stream_block))dlsym(l, "os_activity_stream_for_pid") : NULL;
	void (*resume)(void *) = l ? (void (*)(void *))dlsym(l, "os_activity_stream_resume") : NULL;
	void (*events)(void *, void (^)(void *, uint32_t)) = l ? (void (*)(void *, void (^)(void *, uint32_t)))dlsym(l, "os_activity_stream_set_event_handler") : NULL;
	char *(*text)(void *) = l ? (char *(*)(void *))dlsym(l, "os_log_copy_formatted_message") : NULL;
	uint8_t (*level)(void *) = l ? (uint8_t (*)(void *))dlsym(l, "os_log_get_type") : NULL;

	if (for_pid == NULL || resume == NULL || text == NULL) {
		dprintf(out, "lemxshd: no log stream: %s\n", dlerror());
		return;
	}
	void *s = for_pid(-1, 0x100, ^bool (struct entry *e, int error) {
		if (e == NULL || error != 0) {
			dprintf(out, "lemxshd: log stream: error %d\n", error);
			return true;
		}
		if (e->type != 0x400 || e->pid == 0) {           /* the kernel's own come over its console */
			return true;
		}
		char *t = text(&e->m), line[2000];
		const char *name = e->proc_path ? strrchr(e->proc_path, '/') : NULL;
		struct tm tm;
		time_t sec = e->m.at.tv_sec;
		localtime_r(&sec, &tm);
		int n = snprintf(line, sizeof(line) - 1, "@%02d:%02d:%02d.%03d %s[%d] <%x> %s:%s: %s", tm.tm_hour, tm.tm_min, tm.tm_sec, (int)(e->m.at.tv_usec / 1000),
		    name ? name + 1 : "?", e->pid, level ? level(&e->m) : 0, e->m.subsystem ? e->m.subsystem : "", e->m.category ? e->m.category : "", t ? t : "?");
		n = n > (int)sizeof(line) - 2 ? (int)sizeof(line) - 2 : n;
		line[n++] = '\n';
		write(out, line, n);
		free(t);
		return true;
	});
	if (s == NULL) {
		dprintf(out, "lemxshd: no log stream (errno %d)\n", errno);
		return;
	}
	if (events != NULL) {
		events(s, ^(void *stream, uint32_t event) {
			dprintf(out, "lemxshd: log stream: event %u\n", event);
			if (event == 2 || event == 3) {         /* stopped, or refused: again later */
				exit(1);
			}
		});
	}
	resume(s);
	dispatch_source_t t = dispatch_source_create(DISPATCH_SOURCE_TYPE_TIMER, 0, 0, dispatch_get_global_queue(0, 0));
	dispatch_source_set_timer(t, dispatch_time(DISPATCH_TIME_NOW, 0), 2 * NSEC_PER_SEC, NSEC_PER_SEC);
	dispatch_source_set_event_handler(t, ^{
		if (access(WANTED, F_OK) != 0) {
			exit(0);
		}
	});
	dispatch_resume(t);
	dprintf(out, "lemxshd: log stream asked for\n");
	dispatch_main();
}

int
main(int argc, char **argv)
{
	static char line[1200];
	int n = 0;

	if (argc > 1 && strcmp(argv[1], "--log") == 0) {
		for (;;) {
			int st;
			if (access(WANTED, F_OK) != 0) {
				sleep(2);
				continue;
			}
			pid_t p = lemx_fork();
			if (p == 0) {
				static char *const v[] = { "/usr/libexec/lemxshd", "--stream", NULL };
				lemx_execv(v[0], v);
				_exit(1);
			}
			waitpid(p, &st, 0);
			sleep(5);
		}
	}
	if (argc > 1 && strcmp(argv[1], "--stream") == 0) {
		stream();
		return 1;
	}
	while ((usb = open("/dev/lemxusb", O_RDWR)) < 0) {
		sleep(1);
	}
	signal(SIGPIPE, SIG_IGN);
	for (;;) {
		int c = next();
		if (c < 0 || (c != '\n' && n >= (int)sizeof(line) - 1)) {
			n = 0;
			continue;
		}
		if (c != '\n') {
			line[n++] = (char)c;
			continue;
		}
		line[n] = 0;
		n = 0;
		char *arg = strchr(line, ' ');
		arg = arg ? arg + 1 : line + strlen(line);
		if (!strncmp(line, "ls ", 3)) {
			ls(arg);
		} else if (!strncmp(line, "get ", 4)) {
			get(arg);
		} else if (!strncmp(line, "put ", 4)) {
			put(arg);
		} else if (!strncmp(line, "rm ", 3)) {
			say("%s\n", remove(arg) ? strerror(errno) : "gone");
		} else if (!strncmp(line, "mkdir ", 6)) {
			say("%s\n", mkdir(arg, 0755) ? strerror(errno) : "made");
		} else if (!strncmp(line, "run ", 4)) {
			run(arg);
		} else if (!strcmp(line, "log on")) {
			int f = open(WANTED, O_WRONLY | O_CREAT, 0600);
			say("%s\n", f < 0 ? strerror(errno) : "the system's log is on");
			close(f);
		} else if (!strcmp(line, "log off")) {
			unlink(WANTED);
			say("the system's log is off\n");
		} else if (!strncmp(line, "kill ", 5)) {
			char *e;
			int p = (int)strtol(arg, &e, 10), s = (int)strtol(e, NULL, 10);
			say("%s\n", p > 1 && kill(p, s ? s : SIGTERM) == 0 ? "sent" : strerror(errno));
		} else {
			say("ls PATH, get PATH, put SIZE MODE PATH, rm PATH, mkdir PATH, run PATH ARGUMENTS, kill PID SIGNAL, log on, log off\n");
		}
		write(usb, "\0\0\0\0", 4);
	}
}
