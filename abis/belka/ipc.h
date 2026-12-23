#ifndef _ABIBITS_IPC_H
#define _ABIBITS_IPC_H

/*
 * Belka: System V's interprocess communication, as the kernel's
 * <sys/ipc.h> has it (System V's values, not Linux's).
 */

#include <abi-bits/uid_t.h>
#include <abi-bits/gid_t.h>
#include <abi-bits/mode_t.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef int key_t;

struct ipc_perm {
	uid_t uid;
	gid_t gid;
	uid_t cuid;
	gid_t cgid;
	mode_t mode;
	unsigned int seq;
	key_t key;
	int __pad[5];
};

#define IPC_PRIVATE ((key_t) 0)

#define IPC_CREAT 0001000
#define IPC_EXCL 0002000
#define IPC_NOWAIT 0004000

#define IPC_RMID 10
#define IPC_SET 11
#define IPC_STAT 12

#ifdef __cplusplus
}
#endif

#endif /* _ABIBITS_IPC_H */
