#include <errno.h>
#include <limits.h>
#include <sys/random.h>

#include <mlibc/all-sysdeps.hpp>

/* getrandom over getentropy, whose limit is 256 bytes a call. */
ssize_t getrandom(void *buffer, size_t max_size, unsigned int flags) {
	auto p = static_cast<char *>(buffer);
	size_t done = 0;

	if (flags & ~(GRND_RANDOM | GRND_NONBLOCK)) {
		errno = EINVAL;
		return -1;
	}
	if (max_size > SSIZE_MAX)
		max_size = SSIZE_MAX;
	while (done < max_size) {
		size_t n = max_size - done < 256 ? max_size - done : 256;
		if (int e = mlibc::sysdep<GetEntropy>(p + done, n); e) {
			if (done)
				break;
			errno = e;
			return -1;
		}
		done += n;
	}
	return done;
}
