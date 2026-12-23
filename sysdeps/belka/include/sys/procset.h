#ifndef _SYS_PROCSET_H
#define _SYS_PROCSET_H

/*
 * Belka: the id types priocntl takes. idtype_t is <sys/wait.h>'s, which
 * Belka extends with System V's P_PPID, P_SID, P_CID, P_UID and P_GID;
 * libc turns them into the kernel's values.
 */

#include <sys/types.h>
#include <sys/wait.h>

#define P_MYID (-1)	/* as an id: the caller's own */

#endif /* _SYS_PROCSET_H */
