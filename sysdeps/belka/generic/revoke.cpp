#include <errno.h>
#include <unistd.h>

#include <belka/syscall.hpp>

// Belka: revoke(2), as BSD's, every open of a character device cut off
// (the kernel's 287).

extern "C" int revoke(const char *path) {
	auto r = belka::sc(belka::SYS_revoke, path);
	if (r.error) {
		errno = r.error;
		return -1;
	}
	return 0;
}
