#include <abi-bits/errno.h>
#include <abi-bits/fcntl.h>
#include <abi-bits/stat.h>
#include <abi-bits/vm-flags.h>
#include <abi-bits/wait.h>
#include <bits/ensure.h>
#include <dirent.h>
#include <limits.h>
#include <poll.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/file.h>
#include <sys/resource.h>
#include <sys/utsname.h>
#include <termios.h>
#include <sys/time.h>
#include <sys/times.h>
#include <sys/uio.h>
#include <time.h>
#include <unistd.h>
#include <sys/sysconfig.h>

#include <belka/syscall.hpp>
#include <mlibc/all-sysdeps.hpp>
#include <mlibc/debug.hpp>
#include <mlibc/allocator.hpp>

using belka::sc;

extern "C" [[gnu::visibility("hidden")]] void __mlibc_collect_sproc();

namespace {

int set_cloexec(int fd) {
	return sc(belka::SYS_fcntl, fd, F_SETFD, FD_CLOEXEC).error;
}

/*
 * fd_set bits, here rather than through FD_SET and friends, which are
 * libc functions that ld.so does not have. The mask words begin the
 * structure, whatever their member is called.
 */
__fd_mask *fd_words(fd_set *set) {
	return reinterpret_cast<__fd_mask *>(set);
}

bool fd_isset(int fd, fd_set *set) {
	return fd_words(set)[fd / __NFDBITS] & (__fd_mask{1} << (fd % __NFDBITS));
}

void fd_set_bit(int fd, fd_set *set) {
	fd_words(set)[fd / __NFDBITS] |= __fd_mask{1} << (fd % __NFDBITS);
}

/* The kernel's directory entry: d_ino, d_off, d_reclen, then the name. */
struct kernel_dirent {
	uint64_t d_ino;
	int64_t d_off;
	uint16_t d_reclen;
	char d_name[];
};

} // namespace

namespace mlibc {

void Sysdeps<LibcLog>::operator()(const char *message) {
	sc(belka::SYS_write, 2, message, strlen(message));
	sc(belka::SYS_write, 2, "\n", 1);
}

void Sysdeps<LibcPanic>::operator()() {
	sysdep<LibcLog>("mlibc: panic");
	auto pid = sc(belka::SYS_getpid);
	sc(belka::SYS_kill, pid.value, SIGABRT);
	sysdep<Exit>(127);
}

void Sysdeps<Exit>::operator()(int status) {
	sc(belka::SYS_exit, status);
	__builtin_unreachable();
}

/* The thread pointer is the %fs base, set with __lwp_private(). */
int Sysdeps<TcbSet>::operator()(void *pointer) {
	return sc(belka::SYS_lwpprivate, pointer).error;
}

/*
 * Futexes are Belka's address waits: _lwp_addr_wait sleeps while the
 * word holds the expected value, for a relative time; _lwp_addr_wake
 * wakes one waiter or all of them.
 */
int Sysdeps<FutexWait>::operator()(int *pointer, int expected, const struct timespec *time) {
	return belka::sc(belka::SYS_lwp_addr_wait, pointer, expected, time).error;
}

int Sysdeps<FutexWake>::operator()(int *pointer, bool all) {
	return belka::sc(belka::SYS_lwp_addr_wake, pointer, all ? 0 : 1).error;
}

pid_t Sysdeps<FutexTid>::operator()() {
	return static_cast<pid_t>(belka::sc(belka::SYS_lwpself).value);
}

int Sysdeps<AnonAllocate>::operator()(size_t size, void **pointer) {
	return sysdep<VmMap>(nullptr, size, PROT_READ | PROT_WRITE,
			MAP_PRIVATE | MAP_ANONYMOUS, -1, 0, pointer);
}

int Sysdeps<AnonFree>::operator()(void *pointer, size_t size) {
	return sysdep<VmUnmap>(pointer, size);
}

int Sysdeps<VmMap>::operator()(void *hint, size_t size, int prot, int flags, int fd, off_t offset, void **window) {
	auto r = sc(belka::SYS_mmap, hint, size, prot, flags, fd, offset);
	if (r.error)
		return r.error;
	*window = reinterpret_cast<void *>(r.value);
	return 0;
}

int Sysdeps<VmUnmap>::operator()(void *pointer, size_t size) {
	return sc(belka::SYS_munmap, pointer, size).error;
}

int Sysdeps<Msync>::operator()(void *addr, size_t length, int flags) {
	return sc(belka::SYS_msync, addr, length, flags).error;
}

// Advice is a hint, which POSIX lets the system ignore; Belka's pager
// takes none. Only an unknown kind is an error.
int Sysdeps<PosixMadvise>::operator()(void *, size_t, int advice) {
	switch (advice) {
	case POSIX_MADV_NORMAL:
	case POSIX_MADV_SEQUENTIAL:
	case POSIX_MADV_RANDOM:
	case POSIX_MADV_WILLNEED:
	case POSIX_MADV_DONTNEED:
		return 0;
	default:
		return EINVAL;
	}
}

int Sysdeps<VmProtect>::operator()(void *pointer, size_t size, int prot) {
	return sc(belka::SYS_mprotect, pointer, size, prot).error;
}

int Sysdeps<Open>::operator()(const char *pathname, int flags, mode_t mode, int *fd) {
	return sysdep<Openat>(AT_FDCWD, pathname, flags, mode, fd);
}

int Sysdeps<Openat>::operator()(int dirfd, const char *pathname, int flags, mode_t mode, int *fd) {
	/* The kernel does not take O_CLOEXEC yet: it is set afterwards. */
	auto r = sc(belka::SYS_openat, dirfd, pathname, flags & ~O_CLOEXEC, mode);
	if (r.error)
		return r.error;
	int nfd = static_cast<int>(r.value);
	if (flags & O_CLOEXEC) {
		if (int e = set_cloexec(nfd); e) {
			sc(belka::SYS_close, nfd);
			return e;
		}
	}
	*fd = nfd;
	return 0;
}

int Sysdeps<OpenDir>::operator()(const char *path, int *handle) {
	return sysdep<Open>(path, O_RDONLY | O_DIRECTORY | O_CLOEXEC, 0, handle);
}

/*
 * The kernel's records lack d_type, so they are rewritten into mlibc's
 * struct dirent. A record grows by at most 8 bytes and is at least 24,
 * so reading 3/4 of the buffer's worth always fits.
 */
int Sysdeps<ReadEntries>::operator()(int handle, void *buffer, size_t max_size, size_t *bytes_read) {
	alignas(8) char kbuf[2048];
	size_t ksize = (max_size / 4 * 3) & ~size_t(7);

	if (ksize > sizeof(kbuf))
		ksize = sizeof(kbuf);
	if (ksize < 32)
		return EINVAL;
	auto r = sc(belka::SYS_getdents, handle, kbuf, ksize);
	if (r.error)
		return r.error;

	size_t in = 0, out = 0, n = static_cast<size_t>(r.value);
	auto obuf = static_cast<char *>(buffer);
	while (in < n) {
		auto k = reinterpret_cast<kernel_dirent *>(kbuf + in);
		size_t namelen = strlen(k->d_name);
		size_t reclen = (offsetof(struct dirent, d_name) + namelen + 1 + 7) & ~size_t(7);
		__ensure(out + reclen <= max_size);
		auto d = reinterpret_cast<struct dirent *>(obuf + out);
		d->d_ino = k->d_ino;
		d->d_off = k->d_off;
		d->d_reclen = reclen;
		d->d_type = DT_UNKNOWN;
		memcpy(d->d_name, k->d_name, namelen + 1);
		in += k->d_reclen;
		out += reclen;
	}
	*bytes_read = out;
	return 0;
}

int Sysdeps<Read>::operator()(int fd, void *buf, size_t count, ssize_t *bytes_read) {
	auto r = sc(belka::SYS_read, fd, buf, count);
	if (r.error)
		return r.error;
	*bytes_read = r.value;
	return 0;
}

int Sysdeps<Write>::operator()(int fd, const void *buf, size_t count, ssize_t *bytes_written) {
	auto r = sc(belka::SYS_write, fd, buf, count);
	if (r.error)
		return r.error;
	*bytes_written = r.value;
	return 0;
}

int Sysdeps<Pread>::operator()(int fd, void *buf, size_t n, off_t off, ssize_t *bytes_read) {
	auto r = sc(belka::SYS_pread, fd, buf, n, off);
	if (r.error)
		return r.error;
	*bytes_read = r.value;
	return 0;
}

int Sysdeps<Pwrite>::operator()(int fd, const void *buf, size_t n, off_t off, ssize_t *bytes_written) {
	auto r = sc(belka::SYS_pwrite, fd, buf, n, off);
	if (r.error)
		return r.error;
	*bytes_written = r.value;
	return 0;
}

int Sysdeps<Seek>::operator()(int fd, off_t offset, int whence, off_t *new_offset) {
	auto r = sc(belka::SYS_lseek, fd, offset, whence);
	if (r.error)
		return r.error;
	*new_offset = r.value;
	return 0;
}

/* pipe() returns the read end in %rax and the write end in %rdx. */
int Sysdeps<Poll>::operator()(struct pollfd *fds, nfds_t count, int timeout, int *num_events) {
	auto r = sc(belka::SYS_poll, fds, count, timeout);
	if (r.error)
		return r.error;
	*num_events = static_cast<int>(r.value);
	return 0;
}

/* ppoll(): poll with a timespec, and a signal mask held for the wait. */
int Sysdeps<Ppoll>::operator()(struct pollfd *fds, nfds_t count, const struct timespec *ts,
		const sigset_t *mask, int *num_events) {
	auto r = sc(belka::SYS_pollsys, fds, count, ts, mask);
	if (r.error)
		return r.error;
	*num_events = static_cast<int>(r.value);
	return 0;
}

/* epoll: Linux's interface, Belka's numbers; the mask is held for the wait. */
int Sysdeps<EpollCreate>::operator()(int flags, int *fd) {
	auto r = sc(belka::SYS_epoll_create, flags);
	if (r.error)
		return r.error;
	*fd = static_cast<int>(r.value);
	return 0;
}

int Sysdeps<EpollCtl>::operator()(int epfd, int mode, int fd, struct epoll_event *ev) {
	return sc(belka::SYS_epoll_ctl, epfd, mode, fd, ev).error;
}

int Sysdeps<EpollPwait>::operator()(int epfd, struct epoll_event *ev, int n, int timeout,
		const sigset_t *sigmask, int *raised) {
	auto r = sc(belka::SYS_epoll_wait, epfd, ev, n, timeout, sigmask);
	if (r.error)
		return r.error;
	*raised = static_cast<int>(r.value);
	return 0;
}

/*
 * select() through pollsys: readable is POLLIN or a hang-up or error,
 * writable POLLOUT or an error, and exceptional POLLPRI. The kernel
 * takes the timeout as it is and holds any signal mask for the wait.
 */
int Sysdeps<Pselect>::operator()(int num_fds, fd_set *read_set, fd_set *write_set, fd_set *except_set,
		const struct timespec *timeout, const sigset_t *sigmask, int *num_events) {
	struct pollfd fds[FD_SETSIZE];
	int n = 0;

	if (num_fds < 0 || num_fds > FD_SETSIZE)
		return EINVAL;
	for (int fd = 0; fd < num_fds; fd++) {
		short ev = 0;
		if (read_set && fd_isset(fd, read_set))
			ev |= POLLIN;
		if (write_set && fd_isset(fd, write_set))
			ev |= POLLOUT;
		if (except_set && fd_isset(fd, except_set))
			ev |= POLLPRI;
		if (ev)
			fds[n++] = {fd, ev, 0};
	}
	auto r = sc(belka::SYS_pollsys, fds, n, timeout, sigmask);
	if (r.error)
		return r.error;
	for (int i = 0; i < n; i++)
		if (fds[i].revents & POLLNVAL)
			return EBADF;
	if (read_set)
		memset(read_set, 0, sizeof(fd_set));
	if (write_set)
		memset(write_set, 0, sizeof(fd_set));
	if (except_set)
		memset(except_set, 0, sizeof(fd_set));
	int count = 0;
	for (int i = 0; i < n; i++) {
		short rev = fds[i].revents;
		if (read_set && (fds[i].events & POLLIN) && (rev & (POLLIN | POLLHUP | POLLERR))) {
			fd_set_bit(fds[i].fd, read_set);
			count++;
		}
		if (write_set && (fds[i].events & POLLOUT) && (rev & (POLLOUT | POLLERR))) {
			fd_set_bit(fds[i].fd, write_set);
			count++;
		}
		if (except_set && (fds[i].events & POLLPRI) && (rev & POLLPRI)) {
			fd_set_bit(fds[i].fd, except_set);
			count++;
		}
	}
	*num_events = count;
	return 0;
}

int Sysdeps<Pipe>::operator()(int *fds, int flags) {
	auto r = flags ? sc(belka::SYS_pipe2, flags) : sc(belka::SYS_pipe);
	if (r.error)
		return r.error;
	fds[0] = static_cast<int>(r.value);
	fds[1] = static_cast<int>(r.value2);
	return 0;
}

int Sysdeps<Readv>::operator()(int fd, const struct iovec *iovs, int iovc, ssize_t *bytes_read) {
	auto r = sc(belka::SYS_readv, fd, iovs, iovc);
	if (r.error)
		return r.error;
	*bytes_read = r.value;
	return 0;
}

int Sysdeps<Writev>::operator()(int fd, const struct iovec *iovs, int iovc, ssize_t *bytes_written) {
	auto r = sc(belka::SYS_writev, fd, iovs, iovc);
	if (r.error)
		return r.error;
	*bytes_written = r.value;
	return 0;
}

int Sysdeps<Fsync>::operator()(int fd) {
	return sc(belka::SYS_fsync, fd).error;
}

// The kernel writes a file's data and its inode together: fdatasync is
// fsync, which POSIX allows.
int Sysdeps<Fdatasync>::operator()(int fd) {
	return sc(belka::SYS_fsync, fd).error;
}

int Sysdeps<Chmod>::operator()(const char *pathname, mode_t mode) {
	return sc(belka::SYS_chmod, pathname, mode).error;
}

int Sysdeps<Fchmod>::operator()(int fd, mode_t mode) {
	return sc(belka::SYS_fchmod, fd, mode).error;
}

int Sysdeps<Fchmodat>::operator()(int fd, const char *pathname, mode_t mode, int flags) {
	return sc(belka::SYS_fchmodat, fd, pathname, mode, flags).error;
}

int Sysdeps<Close>::operator()(int fd) {
	return sc(belka::SYS_close, fd).error;
}

int Sysdeps<Dup>::operator()(int fd, int flags, int *newfd) {
	auto r = sc(belka::SYS_dup, fd);
	if (r.error)
		return r.error;
	if (flags & O_CLOEXEC) {
		if (int e = set_cloexec(static_cast<int>(r.value)); e) {
			sc(belka::SYS_close, r.value);
			return e;
		}
	}
	*newfd = static_cast<int>(r.value);
	return 0;
}

int Sysdeps<Dup2>::operator()(int fd, int flags, int newfd) {
	auto r = sc(belka::SYS_fcntl, fd, F_DUP2FD, newfd);
	if (r.error)
		return r.error;
	if (flags & O_CLOEXEC)
		return set_cloexec(newfd);
	return 0;
}

int Sysdeps<Fcntl>::operator()(int fd, int request, va_list args, int *result) {
	long arg = 0;
	if (request == F_SETOWN)
		arg = va_arg(args, int);
	else if (request != F_GETOWN)
		arg = va_arg(args, long);
	bool cloexec = false;

	if (request == F_DUPFD_CLOEXEC) {
		request = F_DUPFD;
		cloexec = true;
	}
	auto r = sc(belka::SYS_fcntl, fd, request, arg);
	if (r.error)
		return r.error;
	if (cloexec) {
		if (int e = set_cloexec(static_cast<int>(r.value)); e) {
			sc(belka::SYS_close, r.value);
			return e;
		}
	}
	*result = static_cast<int>(r.value);
	return 0;
}

/* flock: BSD's whole-file locks, owned by the open file (the kernel's). */
int Sysdeps<Flock>::operator()(int fd, int op) {
	return sc(belka::SYS_flock, fd, op).error;
}

int Sysdeps<Ioctl>::operator()(int fd, unsigned long request, void *arg, int *result) {
	auto r = sc(belka::SYS_ioctl, fd, request, arg);
	if (r.error)
		return r.error;
	if (result)
		*result = static_cast<int>(r.value);
	return 0;
}

/* TCGETA, the System V terminal attribute request, as the isatty() probe. */
int Sysdeps<Isatty>::operator()(int fd) {
	char termio[64];
	return sc(belka::SYS_ioctl, fd, TCGETA, termio).error;
}

/* The terminal calls are System V's ioctls; TCSANOW and the rest pick the TCSETS form. */
int Sysdeps<Tcgetattr>::operator()(int fd, struct termios *attr) {
	return sc(belka::SYS_ioctl, fd, TCGETS, attr).error;
}

int Sysdeps<Tcsetattr>::operator()(int fd, int act, const struct termios *attr) {
	unsigned long req;
	switch (act) {
	case TCSANOW: req = TCSETS; break;
	case TCSADRAIN: req = TCSETSW; break;
	case TCSAFLUSH: req = TCSETSF; break;
	default: return EINVAL;
	}
	return sc(belka::SYS_ioctl, fd, req, attr).error;
}

int Sysdeps<Tcflush>::operator()(int fd, int queue) {
	return sc(belka::SYS_ioctl, fd, TCFLSH, queue).error;
}

int Sysdeps<Tcdrain>::operator()(int fd) {
	return sc(belka::SYS_ioctl, fd, TCSBRK, 1).error;
}

int Sysdeps<Tcflow>::operator()(int fd, int action) {
	return sc(belka::SYS_ioctl, fd, TCXONC, action).error;
}

int Sysdeps<Tcsendbreak>::operator()(int fd, int) {
	return sc(belka::SYS_ioctl, fd, TCSBRK, 0).error;
}

int Sysdeps<Tcgetwinsize>::operator()(int fd, struct winsize *winsz) {
	return sc(belka::SYS_ioctl, fd, TIOCGWINSZ, winsz).error;
}

int Sysdeps<Tcsetwinsize>::operator()(int fd, const struct winsize *winsz) {
	return sc(belka::SYS_ioctl, fd, TIOCSWINSZ, winsz).error;
}

/*
 * Pseudo-terminals, System V's way: /dev/ptmx makes a pair (Open); UNLKPT
 * lets the slave be opened; the slave is /dev/pts/ and the master's minor
 * device number (the low 32 bits), once ISPTM says the file is a master.
 */
constexpr unsigned long belka_ISPTM = ('P' << 8) | 1;
constexpr unsigned long belka_UNLKPT = ('P' << 8) | 2;

int Sysdeps<Unlockpt>::operator()(int fd) {
	return sc(belka::SYS_ioctl, fd, belka_UNLKPT, 0).error;
}

int Sysdeps<Ptsname>::operator()(int fd, char *buffer, size_t length) {
	if (int e = sc(belka::SYS_ioctl, fd, belka_ISPTM, 0).error; e)
		return e;
	struct stat st;
	if (int e = sc(belka::SYS_fstat, fd, &st).error; e)
		return e;
	char digits[12];
	size_t n = 0;
	for (auto m = static_cast<uint32_t>(st.st_rdev); n == 0 || m != 0; m /= 10)
		digits[n++] = static_cast<char>('0' + m % 10);
	const char prefix[] = "/dev/pts/";
	if (sizeof(prefix) + n > length)
		return ERANGE;
	memcpy(buffer, prefix, sizeof(prefix) - 1);
	for (size_t i = 0; i < n; i++)
		buffer[sizeof(prefix) - 1 + i] = digits[n - 1 - i];
	buffer[sizeof(prefix) - 1 + n] = 0;
	return 0;
}

int Sysdeps<Stat>::operator()(fsfd_target fsfdt, int fd, const char *path, int flags, struct stat *statbuf) {
	if (flags & ~(AT_SYMLINK_NOFOLLOW | AT_EMPTY_PATH))
		return EINVAL;
	if (fsfdt == fsfd_target::fd_path && (flags & AT_EMPTY_PATH) && !*path)
		fsfdt = fsfd_target::fd;
	switch (fsfdt) {
	case fsfd_target::fd:
		return sc(belka::SYS_fstat, fd, statbuf).error;
	case fsfd_target::path:
		fd = AT_FDCWD;
		[[fallthrough]];
	case fsfd_target::fd_path:
		return sc(belka::SYS_fstatat, fd, path, statbuf, flags & AT_SYMLINK_NOFOLLOW).error;
	default:
		return EINVAL;
	}
}

/* The kernel's struct statvfs has the C library's layout. */
int Sysdeps<Statvfs>::operator()(const char *path, struct statvfs *out) {
	return sc(belka::SYS_statvfs, path, out).error;
}

int Sysdeps<Fstatvfs>::operator()(int fd, struct statvfs *out) {
	return sc(belka::SYS_fstatvfs, fd, out).error;
}

/* Belka's own utimensat (227); a NULL path names dirfd's file itself. */
int Sysdeps<Utimensat>::operator()(int dirfd, const char *pathname, const struct timespec times[2], int flags) {
	// mlibc uses Linux's empty-path form for descriptor-based time updates.
	// Belka's existing descriptor form uses a null path and no flags.
	if(flags == AT_EMPTY_PATH && pathname && pathname[0] == '\0') {
		pathname = nullptr;
		flags = 0;
	}
	return sc(belka::SYS_utimensat, dirfd, pathname, times, flags).error;
}

/* System V's nice() returns the new nice value less NZERO, as POSIX's does. */
int Sysdeps<Nice>::operator()(int nice, int *new_nice) {
	auto r = sc(belka::SYS_nice, nice);
	if (r.error)
		return r.error;
	*new_nice = static_cast<int>(r.value);
	return 0;
}

/*
 * A socket's own address and its peer's: the kernel copies out as much
 * as fits and gives the whole length.
 */
static int sockname(long call, int fd, struct sockaddr *addr, socklen_t max,
		socklen_t *actual) {
	socklen_t len = max;
	if (int e = sc(call, fd, addr, &len).error; e)
		return e;
	*actual = len;
	return 0;
}

int Sysdeps<Peername>::operator()(int fd, struct sockaddr *addr, socklen_t max,
		socklen_t *actual) {
	return sockname(belka::SYS_getpeername, fd, addr, max, actual);
}

int Sysdeps<Sockname>::operator()(int fd, struct sockaddr *addr, socklen_t max,
		socklen_t *actual) {
	return sockname(belka::SYS_getsockname, fd, addr, max, actual);
}

/*
 * A terminal's name, from its device number: the console is
 * /dev/console and pseudo-terminal slave N is /dev/pts/N (majors 1 and
 * 5, in the upper 32 bits). Belka has no other terminals.
 */
int Sysdeps<Ttyname>::operator()(int fd, char *buf, size_t size) {
	struct stat st;
	if (int e = sc(belka::SYS_fstat, fd, &st).error; e)
		return e;
	if (int e = mlibc::sysdep<Isatty>(fd); e)
		return ENOTTY;
	unsigned long major = static_cast<unsigned long>(st.st_rdev >> 32);
	unsigned long minor = static_cast<unsigned long>(st.st_rdev & 0xffffffffu);
	if (!S_ISCHR(st.st_mode))
		return ENOTTY;

	// Built by hand: this file is in ld.so.1 too, which has no snprintf().
	char name[32];
	size_t n;
	if (major == 1) {
		n = strlen("/dev/console");
		memcpy(name, "/dev/console", n);
	} else if (major == 5) {
		char digits[24];
		size_t k = 0;
		do {
			digits[k++] = static_cast<char>('0' + minor % 10);
			minor /= 10;
		} while (minor != 0);
		n = strlen("/dev/pts/");
		memcpy(name, "/dev/pts/", n);
		while (k > 0)
			name[n++] = digits[--k];
	} else {
		return ENOTTY;
	}
	if (n + 1 > size)
		return ERANGE;
	memcpy(buf, name, n);
	buf[n] = '\0';
	return 0;
}

int Sysdeps<Access>::operator()(const char *path, int mode) {
	return sc(belka::SYS_access, path, mode).error;
}

int Sysdeps<Faccessat>::operator()(int dirfd, const char *pathname, int mode, int flags) {
	return sc(belka::SYS_faccessat, dirfd, pathname, mode, flags).error;
}

int Sysdeps<Readlink>::operator()(const char *path, void *buffer, size_t max_size, ssize_t *length) {
	return sysdep<Readlinkat>(AT_FDCWD, path, buffer, max_size, length);
}

int Sysdeps<Readlinkat>::operator()(int dirfd, const char *path, void *buffer, size_t max_size, ssize_t *length) {
	auto r = sc(belka::SYS_readlinkat, dirfd, path, buffer, max_size);
	if (r.error)
		return r.error;
	*length = r.value;
	return 0;
}

int Sysdeps<Ftruncate>::operator()(int fd, size_t size) {
	return sc(belka::SYS_ftruncate, fd, size).error;
}

/* There is no truncate call: open for writing, which checks permission, and ftruncate. */
int Sysdeps<Truncate>::operator()(const char *path, off_t length) {
	if (length < 0)
		return EINVAL;
	int fd;
	if (int e = sysdep<Open>(path, O_WRONLY | O_CLOEXEC, 0, &fd); e)
		return e;
	int e = sc(belka::SYS_ftruncate, fd, length).error;
	sysdep<Close>(fd);
	return e;
}

int Sysdeps<Chdir>::operator()(const char *path) {
	return sc(belka::SYS_chdir, path).error;
}

int Sysdeps<Fchdir>::operator()(int fd) {
	return sc(belka::SYS_fchdir, fd).error;
}

int Sysdeps<Chroot>::operator()(const char *path) {
	return sc(belka::SYS_chroot, path).error;
}

int Sysdeps<Mkdir>::operator()(const char *path, mode_t mode) {
	return sc(belka::SYS_mkdir, path, mode).error;
}

int Sysdeps<Mkdirat>::operator()(int dirfd, const char *path, mode_t mode) {
	return sc(belka::SYS_mkdirat, dirfd, path, mode).error;
}

int Sysdeps<Mknodat>::operator()(int dirfd, const char *path, int mode, int dev) {
	return sc(belka::SYS_mknodat, dirfd, path, mode, dev).error;
}

/* A FIFO is a node made with mknod, as in System V. */
int Sysdeps<Mkfifoat>::operator()(int dirfd, const char *path, mode_t mode) {
	return sysdep<Mknodat>(dirfd, path, S_IFIFO | (mode & 07777), 0);
}

/*
 * chown, lchown (AT_SYMLINK_NOFOLLOW), and fchown (an empty path with
 * AT_EMPTY_PATH). An id of -1 leaves that id as it is.
 */
int Sysdeps<Fchownat>::operator()(int dirfd, const char *path, uid_t owner, gid_t group, int flags) {
	if (flags & ~(AT_SYMLINK_NOFOLLOW | AT_EMPTY_PATH))
		return EINVAL;
	if ((flags & AT_EMPTY_PATH) && path && !path[0])
		return sc(belka::SYS_fchown, dirfd, owner, group).error;
	return sc(belka::SYS_fchownat, dirfd, path, owner, group, flags & AT_SYMLINK_NOFOLLOW).error;
}

int Sysdeps<Rmdir>::operator()(const char *path) {
	return sc(belka::SYS_rmdir, path).error;
}

int Sysdeps<Unlinkat>::operator()(int dirfd, const char *path, int flags) {
	return sc(belka::SYS_unlinkat, dirfd, path, flags).error;
}

int Sysdeps<Rename>::operator()(const char *path, const char *new_path) {
	return sc(belka::SYS_rename, path, new_path).error;
}

int Sysdeps<Renameat>::operator()(int olddirfd, const char *old_path, int newdirfd, const char *new_path) {
	return sc(belka::SYS_renameat, olddirfd, old_path, newdirfd, new_path).error;
}

int Sysdeps<Link>::operator()(const char *old_path, const char *new_path) {
	return sc(belka::SYS_link, old_path, new_path).error;
}

int Sysdeps<Linkat>::operator()(int olddirfd, const char *old_path, int newdirfd, const char *new_path, int flags) {
	return sc(belka::SYS_linkat, olddirfd, old_path, newdirfd, new_path, flags).error;
}

int Sysdeps<Symlink>::operator()(const char *target_path, const char *link_path) {
	return sc(belka::SYS_symlink, target_path, link_path).error;
}

int Sysdeps<Symlinkat>::operator()(const char *target_path, int dirfd, const char *link_path) {
	return sc(belka::SYS_symlinkat, target_path, dirfd, link_path).error;
}

int Sysdeps<Umask>::operator()(mode_t mode, mode_t *old) {
	auto r = sc(belka::SYS_umask, mode);
	if (r.error)
		return r.error;
	*old = static_cast<mode_t>(r.value);
	return 0;
}

void Sysdeps<Sync>::operator()() {
	sc(belka::SYS_sync);
}

/* The clocks come from clock_gettime() and clock_getres() (210, 211). */
int Sysdeps<ClockGet>::operator()(int clock, time_t *secs, long *nanos) {
	struct timespec ts;
	auto r = sc(belka::SYS_clock_gettime, clock, &ts);
	if (r.error)
		return r.error;
	*secs = ts.tv_sec;
	*nanos = ts.tv_nsec;
	return 0;
}

/* Belka's clock_settime (275): only CLOCK_REALTIME can be set. */
int Sysdeps<ClockSet>::operator()(int clock, time_t secs, long nanos) {
	struct timespec ts;
	ts.tv_sec = secs;
	ts.tv_nsec = nanos;
	return sc(belka::SYS_clock_settime, clock, &ts).error;
}

int Sysdeps<ClockGetres>::operator()(int clock, time_t *secs, long *nanos) {
	struct timespec ts;
	auto r = sc(belka::SYS_clock_getres, clock, &ts);
	if (r.error)
		return r.error;
	*secs = ts.tv_sec;
	*nanos = ts.tv_nsec;
	return 0;
}

int Sysdeps<GetRlimit>::operator()(int resource, struct rlimit *limit) {
	return sc(belka::SYS_getrlimit, resource, limit).error;
}

int Sysdeps<SetRlimit>::operator()(int resource, const struct rlimit *limit) {
	return sc(belka::SYS_setrlimit, resource, limit).error;
}

/* The kernel's struct rusage has the C library's layout. */
int Sysdeps<GetRusage>::operator()(int scope, struct rusage *usage) {
	return sc(belka::SYS_getrusage, scope, usage).error;
}

/* The kernel's struct itimerval has the C library's layout. */
int Sysdeps<SetItimer>::operator()(int which, const struct itimerval *new_value, struct itimerval *old_value) {
	return sc(belka::SYS_setitimer, which, new_value, old_value).error;
}

int Sysdeps<GetItimer>::operator()(int which, struct itimerval *curr_value) {
	return sc(belka::SYS_getitimer, which, curr_value).error;
}

/* times() returns the ticks since boot; struct tms has the same layout. */
int Sysdeps<Times>::operator()(struct tms *tms, clock_t *out) {
	auto r = sc(belka::SYS_times, tms);
	if (r.error)
		return r.error;
	*out = static_cast<clock_t>(r.value);
	return 0;
}

void Sysdeps<Yield>::operator()() {
	sc(belka::SYS_yield);
}

namespace {

int sysconfig(int name, long *ret) {
	auto r = sc(belka::SYS_sysconfig, name);
	if (r.error)
		return r.error;
	*ret = static_cast<long>(r.value);
	return 0;
}

} // namespace

/* The clock tick, which times() counts in, the processor and memory
 * counts and exec's limit, which sysconfig gives; the rest is mlibc's to
 * answer. */
int Sysdeps<Sysconf>::operator()(int num, long *ret) {
	switch (num) {
	case _SC_CLK_TCK:
		*ret = belka::HZ;
		return 0;
	case _SC_RTSIG_MAX:
		*ret = SIGRTMAX - SIGRTMIN + 1;
		return 0;
	case _SC_SIGQUEUE_MAX:
		*ret = 32;
		return 0;
	// A signal stack's sizes are the constants: the kernel's frame does
	// not grow with the processor's state.
	case _SC_MINSIGSTKSZ:
		*ret = MINSIGSTKSZ;
		return 0;
	case _SC_SIGSTKSZ:
		*ret = SIGSTKSZ;
		return 0;
	case _SC_CHILD_MAX:
		// Belka has no per-user process limit: indeterminate, as POSIX
		// lets sysconf() say, not the generic fallback's invented 25.
		*ret = -1;
		return 0;
	// The processor and page counts and exec's limit are the kernel's,
	// from sysconfig.
	case _SC_ARG_MAX:
		return sysconfig(_CONFIG_ARG_MAX, ret);
	case _SC_NPROCESSORS_CONF:
		return sysconfig(_CONFIG_NPROC_CONF, ret);
	case _SC_NPROCESSORS_ONLN:
		return sysconfig(_CONFIG_NPROC_ONLN, ret);
	case _SC_PHYS_PAGES:
		return sysconfig(_CONFIG_PHYS_PAGES, ret);
	case _SC_AVPHYS_PAGES:
		return sysconfig(_CONFIG_AVPHYS_PAGES, ret);
	default:
		return EINVAL;
	}
}

int Sysdeps<Uname>::operator()(struct utsname *buf) {
	return sc(belka::SYS_uname, buf).error;
}

int Sysdeps<GetHostname>::operator()(char *buffer, size_t bufsize) {
	struct utsname u;
	if (int e = sysdep<Uname>(&u); e)
		return e;
	size_t n = strlen(u.nodename);
	if (n >= bufsize)
		return ENAMETOOLONG;
	memcpy(buffer, u.nodename, n + 1);
	return 0;
}

/* getentropy: Belka's call 255, as OpenBSD's: at most 256 bytes. */
int Sysdeps<GetEntropy>::operator()(void *buffer, size_t length) {
	return sc(belka::SYS_getentropy, buffer, length).error;
}

/* sethostname: sysinfo(SI_SET_HOSTNAME), System V's; the name need not end in a NUL. */
int Sysdeps<SetHostname>::operator()(const char *buffer, size_t bufsize) {
	char name[256];
	if (bufsize >= sizeof(name))
		return EINVAL;
	memcpy(name, buffer, bufsize);
	name[bufsize] = 0;
	return sc(belka::SYS_systeminfo, 258 /* SI_SET_HOSTNAME */, name, 0).error;
}

/* getpid() returns the process ID and the parent's; getuid() and getgid() the real and effective IDs. */
pid_t Sysdeps<GetPid>::operator()() {
	return static_cast<pid_t>(sc(belka::SYS_getpid).value);
}

pid_t Sysdeps<GetPpid>::operator()() {
	return static_cast<pid_t>(sc(belka::SYS_getpid).value2);
}

pid_t Sysdeps<GetTid>::operator()() {
	return static_cast<pid_t>(sc(belka::SYS_lwpself).value);
}

uid_t Sysdeps<GetUid>::operator()() {
	return static_cast<uid_t>(sc(belka::SYS_getuid).value);
}

uid_t Sysdeps<GetEuid>::operator()() {
	return static_cast<uid_t>(sc(belka::SYS_getuid).value2);
}

gid_t Sysdeps<GetGid>::operator()() {
	return static_cast<gid_t>(sc(belka::SYS_getgid).value);
}

gid_t Sysdeps<GetEgid>::operator()() {
	return static_cast<gid_t>(sc(belka::SYS_getgid).value2);
}

int Sysdeps<SetUid>::operator()(uid_t uid) {
	return sc(belka::SYS_setuid, uid).error;
}

int Sysdeps<SetEuid>::operator()(uid_t euid) {
	return sc(belka::SYS_seteuid, euid).error;
}

int Sysdeps<SetGid>::operator()(gid_t gid) {
	return sc(belka::SYS_setgid, gid).error;
}

int Sysdeps<SetEgid>::operator()(gid_t egid) {
	return sc(belka::SYS_setegid, egid).error;
}

/* The three ids at once (Belka's 256 to 259, as HP-UX's); -1 keeps one. */
int Sysdeps<SetResuid>::operator()(uid_t ruid, uid_t euid, uid_t suid) {
	return sc(belka::SYS_setresuid, ruid, euid, suid).error;
}

int Sysdeps<SetResgid>::operator()(gid_t rgid, gid_t egid, gid_t sgid) {
	return sc(belka::SYS_setresgid, rgid, egid, sgid).error;
}

int Sysdeps<GetResuid>::operator()(uid_t *ruid, uid_t *euid, uid_t *suid) {
	return sc(belka::SYS_getresuid, ruid, euid, suid).error;
}

int Sysdeps<GetResgid>::operator()(gid_t *rgid, gid_t *egid, gid_t *sgid) {
	return sc(belka::SYS_getresgid, rgid, egid, sgid).error;
}

/* getgroups(0, ...) returns the number of groups alone. */
int Sysdeps<GetGroups>::operator()(size_t size, gid_t *list, int *ret) {
	auto r = sc(belka::SYS_getgroups, size, list);
	if (r.error)
		return r.error;
	*ret = static_cast<int>(r.value);
	return 0;
}

int Sysdeps<SetGroups>::operator()(size_t size, const gid_t *list) {
	return sc(belka::SYS_setgroups, size, list).error;
}

int Sysdeps<GetPgid>::operator()(pid_t pid, pid_t *pgid) {
	auto r = sc(belka::SYS_pgrpsys, belka::PGRP_GETPGID, pid);
	if (r.error)
		return r.error;
	*pgid = static_cast<pid_t>(r.value);
	return 0;
}

int Sysdeps<SetPgid>::operator()(pid_t pid, pid_t pgid) {
	return sc(belka::SYS_pgrpsys, belka::PGRP_SETPGID, pid, pgid).error;
}

int Sysdeps<GetSid>::operator()(pid_t pid, pid_t *sid) {
	auto r = sc(belka::SYS_pgrpsys, belka::PGRP_GETSID, pid);
	if (r.error)
		return r.error;
	*sid = static_cast<pid_t>(r.value);
	return 0;
}

int Sysdeps<SetSid>::operator()(pid_t *sid) {
	auto r = sc(belka::SYS_pgrpsys, belka::PGRP_SETSID);
	if (r.error)
		return r.error;
	*sid = static_cast<pid_t>(r.value);
	return 0;
}

/* fork() returns the other process's ID, and in %rdx whether this is the child. */
int Sysdeps<Execve>::operator()(const char *path, char *const argv[], char *const envp[]) {
	return sc(belka::SYS_execve, path, argv, envp).error;
}

/*
 * waitid() is waitsys(), with mlibc's id types put as the kernel numbers
 * them; it waits by process, process group, or for any child.
 */
int Sysdeps<Waitid>::operator()(idtype_t idtype, id_t id, siginfo_t *info, int options) {
	int kt;
	switch (idtype) {
	case P_PID:
		kt = belka::P_PID;
		break;
	case P_PGID:
		kt = belka::P_PGID;
		break;
	case P_ALL:
		kt = belka::P_ALL;
		break;
	default:
		return EINVAL;
	}
	siginfo_t si;
	memset(&si, 0, sizeof(si));
	auto r = sc(belka::SYS_waitsys, kt, id, &si, options);
	if (r.error)
		return r.error;
	if (info)
		*info = si;
	return 0;
}

/*
 * waitpid() over waitsys(), which reports through a siginfo_t; for
 * wait3() and wait4(), an exited child's user and system time comes
 * in it too, in clock ticks (the rest of *ru is zero).
 */
int Sysdeps<Waitpid>::operator()(pid_t pid, int *status, int flags, struct rusage *ru, pid_t *ret_pid) {
	if (flags & ~(WNOHANG | WUNTRACED | WCONTINUED))
		return EINVAL;

	int idtype;
	long id;
	if (pid == -1) {
		idtype = belka::P_ALL;
		id = 0;
	} else if (pid > 0) {
		idtype = belka::P_PID;
		id = pid;
	} else {
		idtype = belka::P_PGID;
		if (pid == 0) {
			auto g = sc(belka::SYS_pgrpsys, belka::PGRP_GETPGRP);
			id = g.value;
		} else {
			id = -pid;
		}
	}

	siginfo_t si;
	memset(&si, 0, sizeof(si));
	auto r = sc(belka::SYS_waitsys, idtype, id, &si, WEXITED | flags);
	if (r.error)
		return r.error;
	if (si.si_pid != 0 && status) {
		int s = si.si_status;
		switch (si.si_code) {
		case CLD_EXITED:
			*status = (s & 0xff) << 8;
			break;
		case CLD_KILLED:
			*status = s & 0x7f;
			break;
		case CLD_DUMPED:
			*status = (s & 0x7f) | __WCOREFLAG;
			break;
		case CLD_STOPPED:
		case CLD_TRAPPED:
			*status = ((s & 0xff) << 8) | 0x7f;
			break;
		case CLD_CONTINUED:
			*status = 0xffff;
			break;
		default:
			*status = 0;
			break;
		}
	}
	if (ru) {
		memset(ru, 0, sizeof(*ru));
		ru->ru_utime.tv_sec = si.si_utime / belka::HZ;
		ru->ru_utime.tv_usec = si.si_utime % belka::HZ * (1000000 / belka::HZ);
		ru->ru_stime.tv_sec = si.si_stime / belka::HZ;
		ru->ru_stime.tv_usec = si.si_stime % belka::HZ * (1000000 / belka::HZ);
	}
#if !MLIBC_BUILDING_RTLD
	if (si.si_pid && (si.si_code == CLD_EXITED || si.si_code == CLD_KILLED || si.si_code == CLD_DUMPED))
		__mlibc_collect_sproc();
#endif
	*ret_pid = si.si_pid;
	return 0;
}

int Sysdeps<Kill>::operator()(pid_t pid, int sig) {
	return sc(belka::SYS_kill, pid, sig).error;
}

int Sysdeps<Pause>::operator()() {
	return sc(belka::SYS_pause).error;
}

int Sysdeps<Socket>::operator()(int family, int type, int protocol, int *fd) {
	auto result = sc(belka::SYS_socket, family, type, protocol);
	if (result.error)
		return result.error;
	*fd = static_cast<int>(result.value);
	return 0;
}

int Sysdeps<Bind>::operator()(int fd, const struct sockaddr *addr, socklen_t size) {
	return sc(belka::SYS_bind, fd, addr, size).error;
}

int Sysdeps<Listen>::operator()(int fd, int backlog) {
	return sc(belka::SYS_listen, fd, backlog).error;
}

int Sysdeps<Connect>::operator()(int fd, const struct sockaddr *addr, socklen_t size) {
	return sc(belka::SYS_connect, fd, addr, size).error;
}

/*
 * getaddrinfo's AI_ADDRCONFIG: whether each family can be used, as musl
 * decides it, by connecting a datagram socket to its loopback address
 * (which sends nothing). A kernel without the family, or with no route,
 * refuses; loopback counts, so a machine with no network still resolves
 * names for its own servers.
 */
static bool family_usable(const struct sockaddr *addr, socklen_t len) {
	auto r = sc(belka::SYS_socket, addr->sa_family, SOCK_DGRAM, 0);
	if (r.error)
		return false;
	bool ok = sc(belka::SYS_connect, r.value, addr, len).error == 0;
	sc(belka::SYS_close, r.value);
	return ok;
}

int Sysdeps<InetConfigured>::operator()(bool *ipv4, bool *ipv6) {
	/* Bytes in network order: ld.so, which has this file too, has no htons. */
	static const uint8_t addr4[4] = {127, 0, 0, 1};
	struct sockaddr_in lo4{};
	lo4.sin_family = AF_INET;
	lo4.sin_port = 0xffff;
	memcpy(&lo4.sin_addr, addr4, sizeof(addr4));
	struct sockaddr_in6 lo6{};
	lo6.sin6_family = AF_INET6;
	lo6.sin6_port = 0xffff;
	lo6.sin6_addr.s6_addr[15] = 1;
	*ipv4 = family_usable(reinterpret_cast<struct sockaddr *>(&lo4),
			sizeof(lo4));
	*ipv6 = family_usable(reinterpret_cast<struct sockaddr *>(&lo6),
			sizeof(lo6));
	return 0;
}

int Sysdeps<Accept>::operator()(int fd, int *newfd, struct sockaddr *addr,
		socklen_t *size, int flags) {
	auto result = sc(belka::SYS_accept, fd, addr, size, flags);
	if (result.error)
		return result.error;
	*newfd = static_cast<int>(result.value);
	return 0;
}

int Sysdeps<Socketpair>::operator()(int domain, int type, int proto, int *fds) {
	auto result = sc(belka::SYS_socketpair, domain, type, proto);
	if (result.error)
		return result.error;
	fds[0] = static_cast<int>(result.value);
	fds[1] = static_cast<int>(result.value2);
	return 0;
}

int Sysdeps<Sendto>::operator()(int fd, const void *buf, size_t size, int flags,
		const struct sockaddr *addr, socklen_t addrlen, ssize_t *length) {
	auto result = sc(belka::SYS_sendto, fd, buf, size, flags, addr,
			addr ? addrlen : 0);
	if (result.error)
		return result.error;
	*length = result.value;
	return 0;
}

int Sysdeps<Recvfrom>::operator()(int fd, void *buf, size_t size, int flags,
		struct sockaddr *addr, socklen_t *addrlen, ssize_t *length) {
	auto result = sc(belka::SYS_recvfrom, fd, buf, size, flags,
			addrlen ? addr : nullptr, addr ? addrlen : nullptr);
	if (result.error)
		return result.error;
	*length = result.value;
	return 0;
}

int Sysdeps<Shutdown>::operator()(int fd, int how) {
	return sc(belka::SYS_shutdown, fd, how).error;
}

int Sysdeps<SetSockopt>::operator()(int fd, int layer, int number,
		const void *buffer, socklen_t size) {
	return sc(belka::SYS_setsockopt, fd, layer, number, buffer, size).error;
}

int Sysdeps<GetSockopt>::operator()(int fd, int layer, int number,
		void *__restrict buffer, socklen_t *__restrict size) {
	return sc(belka::SYS_getsockopt, fd, layer, number, buffer, size).error;
}

int Sysdeps<Sockatmark>::operator()(int fd, int *out) {
	auto result = sc(belka::SYS_sockatmark, fd);
	if (result.error)
		return result.error;
	*out = static_cast<int>(result.value);
	return 0;
}

/*
 * sendmsg and recvmsg: the kernel's (260 and 261), which on a local
 * socket take any number of pieces and pass descriptors (SCM_RIGHTS).
 * A socket over TPI (TCP, UDP) takes one piece and no ancillary data:
 * there the kernel says EOPNOTSUPP, and a message of several pieces is
 * gathered into one buffer here, or scattered from one, over sendto and
 * recvfrom, so that a datagram stays one datagram.
 */
static int msg_total(const struct msghdr *hdr, size_t *total) {
	size_t n = 0;
	if (hdr->msg_iovlen < 0 || hdr->msg_iovlen > IOV_MAX)
		return EMSGSIZE;
	for (int i = 0; i < hdr->msg_iovlen; i++) {
		if (hdr->msg_iov[i].iov_len > SSIZE_MAX - n)
			return EINVAL;
		n += hdr->msg_iov[i].iov_len;
	}
	*total = n;
	return 0;
}

int Sysdeps<MsgSend>::operator()(int fd, const struct msghdr *hdr, int flags,
		ssize_t *length) {
	size_t total;
	auto result = sc(belka::SYS_sendmsg, fd, hdr, flags);
	if (!result.error) {
		*length = static_cast<ssize_t>(result.value);
		return 0;
	}
	if (result.error != EOPNOTSUPP || hdr->msg_controllen != 0)
		return result.error;
	if (int e = msg_total(hdr, &total); e)
		return e;
	auto to = static_cast<const struct sockaddr *>(hdr->msg_name);
	if (hdr->msg_iovlen <= 1)
		return sysdep<Sendto>(fd, hdr->msg_iovlen ? hdr->msg_iov[0].iov_base : nullptr,
				total, flags, to, hdr->msg_namelen, length);
	auto buf = static_cast<char *>(getAllocator().allocate(total ? total : 1));
	if (!buf)
		return ENOBUFS;
	size_t off = 0;
	for (int i = 0; i < hdr->msg_iovlen; i++) {
		memcpy(buf + off, hdr->msg_iov[i].iov_base, hdr->msg_iov[i].iov_len);
		off += hdr->msg_iov[i].iov_len;
	}
	int e = sysdep<Sendto>(fd, buf, total, flags, to, hdr->msg_namelen, length);
	getAllocator().free(buf);
	return e;
}

int Sysdeps<MsgRecv>::operator()(int fd, struct msghdr *hdr, int flags,
		ssize_t *length) {
	size_t total;
	auto result = sc(belka::SYS_recvmsg, fd, hdr, flags);
	if (!result.error) {
		*length = static_cast<ssize_t>(result.value);
		return 0;
	}
	if (result.error != EOPNOTSUPP)
		return result.error;
	if (int e = msg_total(hdr, &total); e)
		return e;
	auto from = static_cast<struct sockaddr *>(hdr->msg_name);
	socklen_t *fromlen = from ? &hdr->msg_namelen : nullptr;
	int e;
	if (hdr->msg_iovlen <= 1) {
		e = sysdep<Recvfrom>(fd, hdr->msg_iovlen ? hdr->msg_iov[0].iov_base : nullptr,
				total, flags, from, fromlen, length);
	} else {
		auto buf = static_cast<char *>(getAllocator().allocate(total ? total : 1));
		if (!buf)
			return ENOBUFS;
		e = sysdep<Recvfrom>(fd, buf, total, flags, from, fromlen, length);
		if (!e) {
			size_t off = 0, left = static_cast<size_t>(*length);
			for (int i = 0; i < hdr->msg_iovlen && left; i++) {
				size_t n = hdr->msg_iov[i].iov_len < left ? hdr->msg_iov[i].iov_len : left;
				memcpy(hdr->msg_iov[i].iov_base, buf + off, n);
				off += n;
				left -= n;
			}
		}
		getAllocator().free(buf);
	}
	if (!e) {
		hdr->msg_controllen = 0;
		hdr->msg_flags = 0;
	}
	return e;
}
} // namespace mlibc
