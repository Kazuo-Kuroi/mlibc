#include <abi-bits/errno.h>
#include <abi-bits/fcntl.h>
#include <abi-bits/stat.h>
#include <bits/ensure.h>
#include <mlibc/all-sysdeps.hpp>
#include <mlibc/stdlib.hpp>
#include <stdint.h>
#include <string.h>

namespace mlibc {

void randomizeName(char *name) {
	static constexpr char chars[] =
		"ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789";
	static uint32_t counter;
	uint64_t value;

	if(mlibc::sysdep_or_enosys<GetEntropy>(&value, sizeof(value))) {
		// No randomness: names that are at least different.
		value = __atomic_add_fetch(&counter, 1, __ATOMIC_RELAXED);
		value = (value << 32 | static_cast<uint32_t>(reinterpret_cast<uintptr_t>(&value)))
			* 0x9E3779B97F4A7C15;
	}
	for(int i = 0; i < 6; i++) {
		name[i] = chars[value % (sizeof(chars) - 1)];
		value /= sizeof(chars) - 1;
	}
}

int mkostemps(char *pattern, int suffixlen, int flags, int *fd) {
	auto n = strlen(pattern);
	if(n < (6 + static_cast<size_t>(suffixlen))) {
		return EINVAL;
	}

	flags &= ~O_WRONLY;

	for(size_t i = 0; i < 6; i++) {
		if(pattern[n - (6 + suffixlen) + i] == 'X')
			continue;
		return EINVAL;
	}

	for(int i = 0; i < temporaryNameTries; i++) {
		randomizeName(pattern + (n - (6 + suffixlen)));

		if(int e = mlibc::sysdep<Open>(pattern, O_RDWR | O_CREAT | O_EXCL | flags, S_IRUSR | S_IWUSR, fd); !e) {
			return 0;
		}else if(e != EEXIST) {
			return e;
		}
	}

	return EEXIST;
}

} // namespace mlibc
