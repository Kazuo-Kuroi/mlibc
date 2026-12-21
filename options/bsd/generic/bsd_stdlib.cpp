
#include <errno.h>
#include <bits/ensure.h>

#include <limits.h>
#include <stdlib.h>

#include <mlibc/all-sysdeps.hpp>
#include <mlibc/debug.hpp>

int getloadavg(double *samples, int nsample) {
	if (nsample < 0) {
		errno = EINVAL;
		return -1;
	}
	if (nsample > 3) {
		nsample = 3;
	}
	double s[3];
	if (int e = mlibc::sysdep_or_enosys<GetLoadavg>(s); e) {
		errno = e;
		return -1;
	}
	for (int i = 0; i < nsample; i++) {
		samples[i] = s[i];
	}
	return nsample;
}

// Straight from the kernel's generator each time: there is no state here
// that a fork could copy or a core dump show.
void arc4random_buf(void *buffer, size_t size) {
	auto p = static_cast<char *>(buffer);
	while(size) {
		size_t n = size < 256 ? size : 256;
		if(mlibc::sysdep_or_panic<GetEntropy>(p, n))
			mlibc::panicLogger() << "mlibc: arc4random has no randomness" << frg::endlog;
		p += n;
		size -= n;
	}
}

uint32_t arc4random(void) {
	uint32_t v;
	arc4random_buf(&v, sizeof(v));
	return v;
}

uint32_t arc4random_uniform(uint32_t bound) {
	if(bound < 2)
		return 0;
	// 2^32 mod bound: values below it would make some results likelier.
	uint32_t least = -bound % bound, v;
	do
		v = arc4random();
	while(v < least);
	return v % bound;
}

long long strtonum(const char *string, long long min, long long max, const char **error) {
	int saved = errno;
	long long v = 0;
	char *end;
	const char *why = nullptr;

	errno = 0;
	if(min > max) {
		why = "invalid";
	} else {
		v = strtoll(string, &end, 10);
		if(end == string || *end)
			why = "invalid";
		else if((v == LLONG_MIN && errno == ERANGE) || v < min)
			why = "too small";
		else if((v == LLONG_MAX && errno == ERANGE) || v > max)
			why = "too large";
	}
	if(error)
		*error = why;
	if(why) {
		errno = why[0] == 'i' ? EINVAL : ERANGE;
		return 0;
	}
	errno = saved;
	return v;
}
