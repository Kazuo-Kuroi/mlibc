#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include <mlibc/all-sysdeps.hpp>

/*
 * posix_fadvise and posix_fallocate, in the C library: Belka's kernel has
 * no call for either. Advice is checked and then not acted on, which
 * POSIX allows. Allocation writes: zeros past the end of the file, and,
 * where the file has holes, each block's first byte back over itself so
 * that the file system gives the block storage. A write to the same
 * byte from another process between the read and the write back is
 * lost; an O_APPEND descriptor is no different, as pwrite writes where
 * it is told.
 */

namespace {

int check_file(int fd, struct stat *st) {
	if (fstat(fd, st) < 0)
		return errno;
	if (S_ISFIFO(st->st_mode) || S_ISSOCK(st->st_mode))
		return ESPIPE;
	return 0;
}

int put(int fd, const void *buf, size_t len, off_t off) {
	const char *p = static_cast<const char *>(buf);
	while (len > 0) {
		ssize_t n = pwrite(fd, p, len, off);
		if (n < 0) {
			if (errno == EINTR)
				continue;
			return errno;
		}
		p += n;
		len -= static_cast<size_t>(n);
		off += n;
	}
	return 0;
}

} // namespace

namespace mlibc {

int Sysdeps<Fadvise>::operator()(int fd, off_t offset, off_t length, int advice) {
	struct stat st;
	(void)offset;
	if (advice < POSIX_FADV_NORMAL || advice > POSIX_FADV_NOREUSE || length < 0)
		return EINVAL;
	return check_file(fd, &st);
}

int Sysdeps<Fallocate>::operator()(int fd, off_t offset, size_t size) {
	static const char zeros[16384] = {};
	struct stat st;
	int flags;

	// A negative length arrives here as a huge size.
	if (offset < 0 || size == 0 || size > static_cast<size_t>(INT64_MAX))
		return EINVAL;
	if (size > static_cast<size_t>(INT64_MAX - offset))
		return EFBIG;
	if ((flags = fcntl(fd, F_GETFL)) < 0)
		return errno;
	if ((flags & O_ACCMODE) == O_RDONLY)
		return EBADF;
	if (int e = check_file(fd, &st); e)
		return e;
	if (!S_ISREG(st.st_mode))
		return ENODEV;

	const off_t end = offset + static_cast<off_t>(size);
	const off_t block = st.st_blksize > 0 ? st.st_blksize : 4096;

	// Holes within the file: only when it has fewer blocks than bytes.
	if (offset < st.st_size && st.st_blocks * 512 < st.st_size) {
		off_t stop = end < st.st_size ? end : st.st_size;
		for (off_t at = offset; at < stop; at = (at / block + 1) * block) {
			char c;
			ssize_t n;
			while ((n = pread(fd, &c, 1, at)) < 0 && errno == EINTR)
				;
			if (n < 0)
				return errno;
			if (n == 0)
				break;	// shortened meanwhile: the rest is past the end
			if (int e = put(fd, &c, 1, at); e)
				return e;
		}
	}

	// Past the end: zeros up to end.
	if (fstat(fd, &st) < 0)
		return errno;
	for (off_t at = st.st_size; at < end; ) {
		size_t n = sizeof(zeros);
		if (static_cast<off_t>(n) > end - at)
			n = static_cast<size_t>(end - at);
		if (int e = put(fd, zeros, n, at); e)
			return e;
		at += static_cast<off_t>(n);
	}
	return 0;
}

} // namespace mlibc
