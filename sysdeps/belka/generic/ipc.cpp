#include <errno.h>
#include <sys/msg.h>
#include <sys/sem.h>
#include <sys/shm.h>
#include <time.h>

#include <belka/syscall.hpp>
#include <mlibc/all-sysdeps.hpp>

/*
 * System V interprocess communication: the kernel's msgsys (49), shmsys
 * (52) and semsys (53), each with the operation first, as in System V.
 * semsys has Belka's SEMTIMEDOP besides, which takes a relative timeout.
 */

namespace {

// The operations, as the kernel's <sys/shm.h>, <sys/sem.h> and
// <sys/msg.h> have them.
constexpr int SHMAT = 0, SHMCTL = 1, SHMDT = 2, SHMGET = 3, SHMIDS = 4;
constexpr int SEMCTL = 0, SEMGET = 1, SEMOP = 2, SEMTIMEDOP = 3, SEMIDS = 4;
constexpr int MSGGET = 0, MSGCTL = 1, MSGRCV = 2, MSGSND = 3, MSGIDS = 4;

int ids(long sys, int op, int *buf, unsigned int nids, unsigned int *pnids) {
	auto r = belka::sc(sys, op, buf, nids, pnids);
	if (r.error) {
		errno = r.error;
		return -1;
	}
	return 0;
}

} // namespace

namespace mlibc {

int Sysdeps<Shmat>::operator()(void **seg_start, int shmid, const void *shmaddr, int shmflg) {
	auto r = belka::sc(belka::SYS_shmsys, SHMAT, shmid, shmaddr, shmflg);
	if (r.error)
		return r.error;
	*seg_start = reinterpret_cast<void *>(r.value);
	return 0;
}

int Sysdeps<Shmctl>::operator()(int *idx, int shmid, int cmd, struct shmid_ds *buf) {
	auto r = belka::sc(belka::SYS_shmsys, SHMCTL, shmid, cmd, buf);
	if (r.error)
		return r.error;
	*idx = static_cast<int>(r.value);
	return 0;
}

int Sysdeps<Shmdt>::operator()(const void *shmaddr) {
	return belka::sc(belka::SYS_shmsys, SHMDT, shmaddr).error;
}

int Sysdeps<Shmget>::operator()(int *shm_id, key_t key, size_t size, int shmflg) {
	auto r = belka::sc(belka::SYS_shmsys, SHMGET, key, size, shmflg);
	if (r.error)
		return r.error;
	*shm_id = static_cast<int>(r.value);
	return 0;
}

int Sysdeps<Semget>::operator()(key_t key, int n, int fl, int *id) {
	auto r = belka::sc(belka::SYS_semsys, SEMGET, key, n, fl);
	if (r.error)
		return r.error;
	*id = static_cast<int>(r.value);
	return 0;
}

int Sysdeps<Semctl>::operator()(int semid, int semnum, int cmd, void *semun, int *ret) {
	auto r = belka::sc(belka::SYS_semsys, SEMCTL, semid, semnum, cmd, semun);
	if (r.error)
		return r.error;
	*ret = static_cast<int>(r.value);
	return 0;
}

// Belka: semop and semtimedop.
int Sysdeps<Semop>::operator()(int semid, struct sembuf *sops, size_t nsops,
		const struct timespec *timeout) {
	if (timeout)
		return belka::sc(belka::SYS_semsys, SEMTIMEDOP, semid, sops, nsops, timeout).error;
	return belka::sc(belka::SYS_semsys, SEMOP, semid, sops, nsops).error;
}

int Sysdeps<Msgget>::operator()(key_t k, int flag, int *out) {
	auto r = belka::sc(belka::SYS_msgsys, MSGGET, k, flag);
	if (r.error)
		return r.error;
	*out = static_cast<int>(r.value);
	return 0;
}

int Sysdeps<Msgctl>::operator()(int q, int cmd, struct msqid_ds *buf) {
	return belka::sc(belka::SYS_msgsys, MSGCTL, q, cmd, buf).error;
}

int Sysdeps<Msgrcv>::operator()(int msqid, void *msgp, size_t msgsz, long msgtyp, int msgflg,
		ssize_t *out) {
	auto r = belka::sc(belka::SYS_msgsys, MSGRCV, msqid, msgp, msgsz, msgtyp, msgflg);
	if (r.error)
		return r.error;
	*out = static_cast<ssize_t>(r.value);
	return 0;
}

int Sysdeps<Msgsnd>::operator()(int msqid, const void *msgp, size_t msgsz, int msgflg) {
	return belka::sc(belka::SYS_msgsys, MSGSND, msqid, msgp, msgsz, msgflg).error;
}

} // namespace mlibc

/*
 * Belka: the ids of the segments, sets and queues there are (as many as
 * buf holds; *pnids is how many there are), for ipcs.
 */
int shmids(int *buf, unsigned int nids, unsigned int *pnids) {
	return ids(belka::SYS_shmsys, SHMIDS, buf, nids, pnids);
}

int semids(int *buf, unsigned int nids, unsigned int *pnids) {
	return ids(belka::SYS_semsys, SEMIDS, buf, nids, pnids);
}

int msgids(int *buf, unsigned int nids, unsigned int *pnids) {
	return ids(belka::SYS_msgsys, MSGIDS, buf, nids, pnids);
}
