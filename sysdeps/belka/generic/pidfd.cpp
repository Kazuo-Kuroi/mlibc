#include <errno.h>
#include <sys/pidfd.h>

#include <belka/syscall.hpp>

/*
 * Process descriptors: Belka's calls (266-268), as Linux has them.
 * mlibc's own wrappers are its Linux option's, which Belka does not
 * take whole; these call the kernel directly.
 */

int pidfd_open(pid_t pid, unsigned int flags) {
	auto r = belka::sc(belka::SYS_pidfd_open, pid, flags);
	if (r.error) {
		errno = r.error;
		return -1;
	}
	return static_cast<int>(r.value);
}

pid_t pidfd_getpid(int fd) {
	auto r = belka::sc(belka::SYS_pidfd_getpid, fd);
	if (r.error) {
		errno = r.error;
		return -1;
	}
	return static_cast<pid_t>(r.value);
}

int pidfd_send_signal(int pidfd, int sig, siginfo_t *info, unsigned int flags) {
	auto r = belka::sc(belka::SYS_pidfd_send_signal, pidfd, sig, info, flags);
	if (r.error) {
		errno = r.error;
		return -1;
	}
	return 0;
}
