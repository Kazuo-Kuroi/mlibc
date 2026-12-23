#ifndef _ABIBITS_SHM_H
#define _ABIBITS_SHM_H

/* Belka: System V shared memory, as the kernel's <sys/shm.h> has it. */

#include <bits/ansi/time_t.h>
#include <abi-bits/pid_t.h>
#include <bits/size_t.h>
#include <sys/ipc.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef unsigned long shmatt_t;

struct shmid_ds {
	struct ipc_perm shm_perm;
	size_t shm_segsz;
	pid_t shm_lpid;
	pid_t shm_cpid;
	shmatt_t shm_nattch;
	time_t shm_atime;
	time_t shm_dtime;
	time_t shm_ctime;
	long __pad[4];
};

#define SHM_RDONLY 0010000
#define SHM_RND 0020000
#define SHMLBA 4096

#ifdef __cplusplus
}
#endif

#endif /* _ABIBITS_SHM_H */
