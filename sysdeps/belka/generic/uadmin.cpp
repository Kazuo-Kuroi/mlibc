#include <errno.h>
#include <sys/swap.h>
#include <sys/uadmin.h>

#include <belka/syscall.hpp>

/*
 * uadmin is System V's call 55; swapctl is uadmin(A_SWAPCTL, cmd, arg),
 * whose value is the command's answer (SC_GETNSWP, SC_LIST).
 */

int uadmin(int cmd, int fcn, uintptr_t mdep) {
	auto r = belka::sc(belka::SYS_uadmin, cmd, fcn, mdep);
	if (r.error) {
		errno = r.error;
		return -1;
	}
	return static_cast<int>(r.value);
}

int swapctl(int cmd, void *arg) {
	return uadmin(A_SWAPCTL, cmd, reinterpret_cast<uintptr_t>(arg));
}
