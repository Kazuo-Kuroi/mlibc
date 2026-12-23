#include <errno.h>
#include <stdint.h>
#include <sys/mman.h>
#include <unistd.h>

#include <belka/syscall.hpp>
#include <mlibc/all-sysdeps.hpp>

// Belka: memory locking, over System V's memcntl (the kernel's 131).

namespace {

// [addr, addr + len) widened to whole pages, as mlock may be given any.
void pages(const void *addr, size_t len, uintptr_t *base, size_t *size) {
	uintptr_t page = static_cast<uintptr_t>(sysconf(_SC_PAGESIZE));
	uintptr_t a = reinterpret_cast<uintptr_t>(addr);
	*base = a & ~(page - 1);
	*size = len == 0 ? 0 : len + (a - *base);
}

} // namespace

extern "C" int memcntl(void *addr, size_t len, int cmd, void *arg, int attr, int mask) {
	auto r = belka::sc(belka::SYS_memcntl, addr, len, cmd, arg, attr, mask);
	if (r.error) {
		errno = r.error;
		return -1;
	}
	return 0;
}

namespace mlibc {

int Sysdeps<Mlock>::operator()(const void *addr, size_t len) {
	uintptr_t base;
	size_t size;
	pages(addr, len, &base, &size);
	return belka::sc(belka::SYS_memcntl, base, size, MC_LOCK, 0, 0, 0).error;
}

int Sysdeps<Munlock>::operator()(const void *addr, size_t len) {
	uintptr_t base;
	size_t size;
	pages(addr, len, &base, &size);
	return belka::sc(belka::SYS_memcntl, base, size, MC_UNLOCK, 0, 0, 0).error;
}

int Sysdeps<Mlockall>::operator()(int flags) {
	return belka::sc(belka::SYS_memcntl, 0, 0, MC_LOCKAS, flags, 0, 0).error;
}

int Sysdeps<Munlockall>::operator()() {
	return belka::sc(belka::SYS_memcntl, 0, 0, MC_UNLOCKAS, 0, 0, 0).error;
}

int Sysdeps<Mincore>::operator()(void *addr, size_t len, unsigned char *vec) {
	return belka::sc(belka::SYS_mincore, addr, len, vec).error;
}

} // namespace mlibc
