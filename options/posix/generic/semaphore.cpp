#include <semaphore.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

#include <frg/mutex.hpp>
#include <mlibc/lock.hpp>

#include <bits/ensure.h>
#include <mlibc/all-sysdeps.hpp>
#include <mlibc/debug.hpp>
#include <mlibc/time-helpers.hpp>

static constexpr unsigned int semaphoreHasWaiters = static_cast<uint32_t>(1 << 31);
static constexpr unsigned int semaphoreCountMask = static_cast<uint32_t>(1 << 31) - 1;

int sem_init(sem_t *sem, int pshared, unsigned int initial_count) {
	// A shared semaphore is the same word in shared memory: the futex
	// calls must meet across processes that map it (Belka's do).
	(void)pshared;

	if (initial_count > SEM_VALUE_MAX) {
		errno = EINVAL;
		return -1;
	}

	sem->__mlibc_count = initial_count;

	return 0;
}

int sem_destroy(sem_t *) {
	return 0;
}

int sem_wait(sem_t *sem) {
	unsigned int state = 0;

	while (1) {
		if (!(state & semaphoreCountMask)) {
			if (__atomic_compare_exchange_n(&sem->__mlibc_count, &state, semaphoreHasWaiters,
						false, __ATOMIC_ACQUIRE, __ATOMIC_ACQUIRE)) {
				int e = mlibc::sysdep<FutexWait>((int *)&sem->__mlibc_count, state, nullptr);
				if (e == 0 || e == EAGAIN) {
					continue;
				} else if (e == EINTR) {
					errno = EINTR;
					return -1;
				} else {
					mlibc::panicLogger() << "sys_futex_wait() failed with error code " << e << frg::endlog;
				}
			}
		} else {
			unsigned int desired = (state - 1);
			if (__atomic_compare_exchange_n(&sem->__mlibc_count, &state, desired, false,
						__ATOMIC_ACQUIRE, __ATOMIC_RELAXED))
				return 0;
		}
	}
}

int sem_timedwait(sem_t *sem, const struct timespec *abstime) {
	return sem_clockwait(sem, CLOCK_REALTIME, abstime);
}

int sem_clockwait(sem_t *sem, clockid_t clockid, const struct timespec *abstime) {
	unsigned int state = 0;

	while (1) {
		if (!(state & semaphoreCountMask)) {
			if (__atomic_compare_exchange_n(
			        &sem->__mlibc_count,
			        &state,
			        semaphoreHasWaiters,
			        false,
			        __ATOMIC_ACQUIRE,
			        __ATOMIC_ACQUIRE
			    )) {
				// Adjust for the fact that sys_futex_wait accepts a *timeout*, but
				// we accept an *absolute time*.
				struct timespec timeout;
				if (!mlibc::time_absolute_to_relative(clockid, abstime, &timeout)) {
					errno = EINVAL;
					return -1;
				}

				if (timeout.tv_sec == 0 && timeout.tv_nsec == 0) {
					errno = ETIMEDOUT;
					return -1;
				}

				int e = mlibc::sysdep<FutexWait>((int *)&sem->__mlibc_count, state, &timeout);

				if (e == 0 || e == EAGAIN) {
					continue;
				} else if (e == EINTR || e == ETIMEDOUT) {
					errno = e;
					return -1;
				} else {
					mlibc::panicLogger()
					    << "sys_futex_wait() failed with error code " << e << frg::endlog;
				}
			}
		} else {
			unsigned int desired = (state - 1);
			if (__atomic_compare_exchange_n(
			        &sem->__mlibc_count, &state, desired, false, __ATOMIC_ACQUIRE, __ATOMIC_RELAXED
			    ))
				return 0;
		}
	}
}

int sem_post(sem_t *sem) {
	auto state = __atomic_load_n(&sem->__mlibc_count, __ATOMIC_RELAXED);

	while (true) {
		auto count = state & semaphoreCountMask;

		if (count + 1 > SEM_VALUE_MAX) {
			errno = EOVERFLOW;
			return -1;
		}

		auto new_state = (count + 1) | (state & semaphoreHasWaiters);

		if (__atomic_compare_exchange_n(&sem->__mlibc_count, &state, new_state, true, __ATOMIC_RELEASE, __ATOMIC_RELAXED))
			break;
	}

	if (state & semaphoreHasWaiters)
		if (int e = mlibc::sysdep<FutexWake>((int *)&sem->__mlibc_count, true); e)
			__ensure(!"sys_futex_wake() failed");

	return 0;
}

// Named semaphores are files in /dev/shm, as shm_open's objects are:
// "/name" is /dev/shm/sem.name, holding one sem_t, which each opener
// maps shared. A new one is made under a temporary name, initialised,
// and then linked to its name, so no opener sees it half made. A
// process that opens the same semaphore again gets the same address
// (POSIX asks it), so the mappings are counted, by file.

namespace {

constexpr int semMaxOpen = 256; // _POSIX_SEM_NSEMS_MAX

struct NamedSem {
	dev_t dev;
	ino_t ino;
	sem_t *sem;
	int refs;
};

NamedSem namedSems[semMaxOpen];
FutexLock namedSemsLock;

// The file of a semaphore's name, or EINVAL / ENAMETOOLONG.
int semPath(const char *name, char *path, size_t size) {
	if (*name == '/')
		name++;
	if (!*name || strchr(name, '/'))
		return EINVAL;
	if (strlen(name) > NAME_MAX - 4)
		return ENAMETOOLONG;
	snprintf(path, size, "/dev/shm/sem.%s", name);
	return 0;
}

// Map an open semaphore file (fd is closed), or return the mapping this
// process already has of it.
sem_t *semMap(int fd) {
	struct stat st;
	if (fstat(fd, &st) < 0) {
		close(fd);
		return SEM_FAILED;
	}
	if (st.st_size < static_cast<off_t>(sizeof(sem_t))) {
		close(fd);
		errno = EINVAL;
		return SEM_FAILED;
	}

	frg::unique_lock lock{namedSemsLock};
	NamedSem *free = nullptr;
	for (auto &n : namedSems) {
		if (n.refs > 0 && n.dev == st.st_dev && n.ino == st.st_ino) {
			n.refs++;
			close(fd);
			return n.sem;
		}
		if (!n.refs && !free)
			free = &n;
	}
	if (!free) {
		close(fd);
		errno = EMFILE;
		return SEM_FAILED;
	}
	void *p = mmap(nullptr, sizeof(sem_t), PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	close(fd);
	if (p == MAP_FAILED)
		return SEM_FAILED;
	free->dev = st.st_dev;
	free->ino = st.st_ino;
	free->sem = static_cast<sem_t *>(p);
	free->refs = 1;
	return free->sem;
}

// Make a semaphore and link it to path: 0, EEXIST, or another error.
int semCreate(const char *path, mode_t mode, unsigned int value) {
	static unsigned int serial;
	char tmp[PATH_MAX];
	int fd = -1;

	for (int tries = 0; tries < 100 && fd < 0; tries++) {
		snprintf(tmp, sizeof(tmp), "/dev/shm/sem.%d.%u.tmp", getpid(),
				__atomic_fetch_add(&serial, 1, __ATOMIC_RELAXED));
		fd = open(tmp, O_RDWR | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, mode);
		if (fd < 0 && errno != EEXIST)
			return errno;
	}
	if (fd < 0)
		return EEXIST;

	sem_t init;
	sem_init(&init, 1, value);
	int e = 0;
	if (write(fd, &init, sizeof(init)) != static_cast<ssize_t>(sizeof(init)))
		e = errno ? errno : EIO;
	else if (link(tmp, path) < 0)
		e = errno;
	unlink(tmp);
	close(fd);
	return e;
}

} // namespace

sem_t *sem_open(const char *name, int flags, ...) {
	mode_t mode = 0;
	unsigned int value = 0;
	char path[PATH_MAX];

	if (flags & O_CREAT) {
		va_list ap;
		va_start(ap, flags);
		mode = va_arg(ap, mode_t);
		value = va_arg(ap, unsigned int);
		va_end(ap);
	}
	if ((flags & ~(O_CREAT | O_EXCL)) || value > SEM_VALUE_MAX) {
		errno = EINVAL;
		return SEM_FAILED;
	}
	if (int e = semPath(name, path, sizeof(path)); e) {
		errno = e;
		return SEM_FAILED;
	}

	for (;;) {
		if ((flags & (O_CREAT | O_EXCL)) != (O_CREAT | O_EXCL)) {
			int fd = open(path, O_RDWR | O_NOFOLLOW | O_CLOEXEC);
			if (fd >= 0)
				return semMap(fd);
			if (errno != ENOENT || !(flags & O_CREAT))
				return SEM_FAILED;
		}
		int e = semCreate(path, mode, value);
		if (!e) {
			int fd = open(path, O_RDWR | O_NOFOLLOW | O_CLOEXEC);
			if (fd >= 0)
				return semMap(fd);
			if (errno != ENOENT)
				return SEM_FAILED;
			continue; // unlinked at once: make it again
		}
		if (e != EEXIST || (flags & O_EXCL)) {
			errno = e;
			return SEM_FAILED;
		}
		// Someone else made it first: open theirs.
	}
}

int sem_close(sem_t *sem) {
	frg::unique_lock lock{namedSemsLock};
	for (auto &n : namedSems) {
		if (n.refs > 0 && n.sem == sem) {
			if (!--n.refs)
				munmap(sem, sizeof(sem_t));
			return 0;
		}
	}
	errno = EINVAL;
	return -1;
}

int sem_getvalue(sem_t *sem, int *sval) {
	auto state = __atomic_load_n(&sem->__mlibc_count, __ATOMIC_RELAXED);
	*sval = state & semaphoreCountMask;
	return 0;
}

int sem_unlink(const char *name) {
	char path[PATH_MAX];
	if (int e = semPath(name, path, sizeof(path)); e) {
		errno = e;
		return -1;
	}
	return unlink(path);
}

int sem_trywait(sem_t *sem) {
	while (true) {
		auto state = __atomic_load_n(&sem->__mlibc_count, __ATOMIC_ACQUIRE);

		if ((state & semaphoreHasWaiters) || !state) {
			errno = EAGAIN;
			return -1;
		}

		auto desired = state - 1;
		if (__atomic_compare_exchange_n(&sem->__mlibc_count, &state, desired, false, __ATOMIC_ACQUIRE, __ATOMIC_RELAXED)) {
			return 0;
		}
	}
}
