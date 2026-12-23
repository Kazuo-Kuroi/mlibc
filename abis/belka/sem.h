#ifndef _ABIBITS_SEM_H
#define _ABIBITS_SEM_H

/* Belka: System V semaphores, as the kernel's <sys/sem.h> has them. */

#include <abi-bits/time.h>
#include <abi-bits/ipc.h>

#define SEM_UNDO 0010000

#define GETNCNT 3
#define GETPID 4
#define GETVAL 5
#define GETALL 6
#define GETZCNT 7
#define SETVAL 8
#define SETALL 9

struct sembuf {
	unsigned short sem_num;
	short sem_op;
	short sem_flg;
};

struct semid_ds {
	struct ipc_perm sem_perm;
	unsigned short sem_nsems;
	unsigned short __pad0[3];
	time_t sem_otime;
	time_t sem_ctime;
	long __pad[4];
};

#endif /* _ABIBITS_SEM_H */
