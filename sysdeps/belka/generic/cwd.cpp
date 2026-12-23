#include <abi-bits/errno.h>
#include <stddef.h>

#include <belka/syscall.hpp>
#include <mlibc/all-sysdeps.hpp>

/*
 * getcwd() asks the kernel, which names the current directory from the
 * process's root by climbing it itself. Walking ".." from here, as
 * System V's C library did, fails under a directory that can be
 * searched but not read.
 */

namespace mlibc {

int Sysdeps<GetCwd>::operator()(char *buffer, size_t size) {
	return belka::sc(belka::SYS_getcwd, buffer, size).error;
}

} // namespace mlibc
