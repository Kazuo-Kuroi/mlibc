#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <stropts.h>
#include <syslog.h>
#include <unistd.h>
#include <sys/strlog.h>

#include <frg/mutex.hpp>
#include <mlibc/lock.hpp>

/*
 * syslog on Belka, as on System V: each message is put to the log
 * driver's /dev/conslog, a log_ctl with its priority in the control
 * part and "ident[pid]: text" in the data part; the driver passes it
 * to syslogd, which stamps it with the time. With LOG_CONS, a message
 * that cannot be put goes to the console instead; with LOG_PERROR, to
 * standard error as well.
 */

static char log_ident[32];
static int log_options;
static int log_facility = LOG_USER;
static int log_fd = -1;
static int log_mask = 0xff;
static FutexLock __syslog_lock;

static void open_locked() {
	if (log_fd < 0)
		log_fd = open("/dev/conslog", O_WRONLY | O_NOCTTY | O_CLOEXEC);
}

void closelog(void) {
	frg::unique_lock<FutexLock> holder{__syslog_lock};
	if (log_fd >= 0)
		close(log_fd);
	log_fd = -1;
}

void openlog(const char *ident, int options, int facility) {
	frg::unique_lock<FutexLock> holder{__syslog_lock};
	if (ident) {
		size_t n = strnlen(ident, sizeof log_ident - 1);
		memcpy(log_ident, ident, n);
		log_ident[n] = 0;
	} else {
		log_ident[0] = 0;
	}
	log_options = options;
	if (facility != 0 && (facility & ~LOG_FACMASK) == 0)
		log_facility = facility;
	if (options & LOG_NDELAY)
		open_locked();
}

int setlogmask(int mask) {
	frg::unique_lock<FutexLock> holder{__syslog_lock};
	int old = log_mask;
	if (mask != 0)
		log_mask = mask;
	return old;
}

static void send_locked(int priority, const char *format, va_list ap, int errno_save) {
	if (!(LOG_MASK(LOG_PRI(priority)) & log_mask))
		return;
	if (!(priority & LOG_FACMASK))
		priority |= log_facility;

	char buf[LOGMSGSZ];
	int hlen = 0;
	if (log_ident[0] && (log_options & LOG_PID))
		hlen = snprintf(buf, sizeof buf, "%s[%d]: ", log_ident, (int)getpid());
	else if (log_ident[0])
		hlen = snprintf(buf, sizeof buf, "%s: ", log_ident);
	if (hlen < 0 || (size_t)hlen >= sizeof buf)
		hlen = 0;
	errno = errno_save;
	int n = vsnprintf(buf + hlen, sizeof buf - hlen, format, ap);
	if (n < 0)
		return;
	size_t len = hlen + n;
	if (len >= sizeof buf)
		len = sizeof buf - 1;
	while (len > 0 && buf[len - 1] == '\n')
		len--;

	struct log_ctl lc;
	memset(&lc, 0, sizeof lc);
	lc.flags = SL_CONSOLE;
	lc.pri = priority;
	struct strbuf ctl = {sizeof lc, sizeof lc, reinterpret_cast<char *>(&lc)};
	struct strbuf data = {(int)len, (int)len, buf};

	open_locked();
	if ((log_fd < 0 || putmsg(log_fd, &ctl, &data, 0) < 0) &&
	    (log_options & LOG_CONS)) {
		int fd = open("/dev/console", O_WRONLY | O_NOCTTY | O_CLOEXEC);
		if (fd >= 0) {
			dprintf(fd, "%.*s\r\n", (int)len, buf);
			close(fd);
		}
	}
	if (log_options & LOG_PERROR)
		dprintf(STDERR_FILENO, "%.*s\n", (int)len, buf);
}

void vsyslog(int priority, const char *format, va_list ap) {
	int errno_save = errno;
	int cs;

	if (priority & ~(LOG_PRIMASK | LOG_FACMASK))
		return;
	pthread_setcancelstate(PTHREAD_CANCEL_DISABLE, &cs);
	{
		frg::unique_lock<FutexLock> holder{__syslog_lock};
		send_locked(priority, format, ap, errno_save);
	}
	pthread_setcancelstate(cs, nullptr);
	errno = errno_save;
}

void syslog(int priority, const char *format, ...) {
	va_list ap;
	va_start(ap, format);
	vsyslog(priority, format, ap);
	va_end(ap);
}
