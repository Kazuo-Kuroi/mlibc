#include <aio.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <signal.h>
#include <stdint.h>
#include <time.h>
#include <unistd.h>

#include <belka/syscall.hpp>
#include <mlibc/all-sysdeps.hpp>

namespace {

enum class State { free, queued, running, done };
enum class Op { read, write, sync };

struct Request {
	const struct aiocb *key;
	State state;
	Op op;
	uint64_t ticket;
	int fd;			// the private reference, while queued or running
	int user_fd;		// the descriptor the caller named
	int group;		// its lio_listio group, or -1
	off_t offset;
	void *buffer;
	size_t bytes;
	struct sigevent event;
	ssize_t result;
	int error;
};

Request requests[64];

// A lio_listio(LIO_NOWAIT) list with a notification: sent when the last
// of its requests is done (or cancelled).
struct Group {
	bool used;
	int remaining;
	struct sigevent event;
};
Group groups[16];
pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
pthread_cond_t changed = PTHREAD_COND_INITIALIZER;
bool worker_started;
uint64_t next_ticket;
alignas(4) int completed;

void block_signals(sigset_t *old) {
	sigset_t all;
	sigfillset(&all);
	pthread_sigmask(SIG_SETMASK, &all, old);
}

// Result queries may run from a signal handler. Block signals while
// taking the registry lock and keep their paths free of allocation.
class Guard {
public:
	Guard() {
		block_signals(&old_);
		pthread_mutex_lock(&lock);
	}
	~Guard() {
		pthread_mutex_unlock(&lock);
		pthread_sigmask(SIG_SETMASK, &old_, nullptr);
	}
private:
	sigset_t old_;
};

Request *find(const struct aiocb *cb) {
	for (auto &r : requests)
		if (r.state != State::free && r.key == cb)
			return &r;
	return nullptr;
}

Request *next_request() {
	Request *oldest = nullptr;
	for (auto &r : requests)
		if (r.state == State::queued && (!oldest || r.ticket < oldest->ticket))
			oldest = &r;
	return oldest;
}

// Signals to send once the lock is dropped: a request's and its group's.
struct Notes {
	struct sigevent event[2 * 64];
	int count;
};

void post(const struct sigevent &event) {
	struct sigevent copy = event;
	const struct timespec retry = {0, 1000000};
	while (belka::sc(belka::SYS_aio_notify, copy.sigev_signo,
			&copy.sigev_value).error == EAGAIN)
		nanosleep(&retry, nullptr);
}

void post_all(const Notes &notes) {
	for (int i = 0; i < notes.count; i++)
		post(notes.event[i]);
	if (notes.count >= 0)
		mlibc::sysdep<FutexWake>(&completed, true);
}

// Finish r with result and error; the lock is held.
void finish(Request *r, ssize_t result, int error, Notes *notes) {
	if (r->fd >= 0)
		close(r->fd);
	r->fd = -1;
	r->result = result;
	r->error = error;
	r->state = State::done;
	__atomic_add_fetch(&completed, 1, __ATOMIC_RELEASE);
	if (r->event.sigev_notify == SIGEV_SIGNAL)
		notes->event[notes->count++] = r->event;
	if (r->group >= 0) {
		Group &g = groups[r->group];
		if (--g.remaining == 0) {
			if (g.event.sigev_notify == SIGEV_SIGNAL)
				notes->event[notes->count++] = g.event;
			g.used = false;
		}
		r->group = -1;
	}
}

void *worker(void *) {
	block_signals(nullptr);
	for (;;) {
		pthread_mutex_lock(&lock);
		Request *r;
		while (!(r = next_request()))
			pthread_cond_wait(&changed, &lock);
		r->state = State::running;
		pthread_mutex_unlock(&lock);

		ssize_t result = -1;
		do {
			switch (r->op) {
			case Op::read:
				result = pread(r->fd, r->buffer, r->bytes, r->offset);
				break;
			case Op::write:
				if (fcntl(r->fd, F_GETFL) & O_APPEND)
					result = write(r->fd, r->buffer, r->bytes);
				else
					result = pwrite(r->fd, r->buffer, r->bytes, r->offset);
				break;
			case Op::sync:
				result = fsync(r->fd);
				break;
			}
		} while (result < 0 && errno == EINTR);
		int error = result < 0 ? errno : 0;
		Notes notes;
		notes.count = 0;

		pthread_mutex_lock(&lock);
		finish(r, result, error, &notes);
		pthread_mutex_unlock(&lock);
		post_all(notes);
	}
}

bool valid_event(const struct sigevent &event) {
	if (event.sigev_notify != SIGEV_NONE && event.sigev_notify != SIGEV_SIGNAL)
		return false;
	return event.sigev_notify != SIGEV_SIGNAL ||
		(event.sigev_signo > 0 && event.sigev_signo < _NSIG);
}

// Queue cb under the lock, the caller holding it; group is -1 or a used group.
int submit_locked(struct aiocb *cb, Op op, int group) {
	if (!cb || (op != Op::sync && (cb->aio_reqprio != 0 || cb->aio_offset < 0)))
		return EINVAL;
	const auto event = cb->aio_sigevent;
	if (!valid_event(event))
		return EINVAL;

	if (find(cb))
		return EINVAL;
	Request *slot = nullptr;
	for (auto &r : requests)
		if (r.state == State::free) {
			slot = &r;
			break;
		}
	if (!slot)
		return EAGAIN;

	auto duplicate = belka::sc(belka::SYS_aio_dup, cb->aio_fildes);
	if (duplicate.error)
		return duplicate.error == EMFILE ? EAGAIN : duplicate.error;
	int fd = static_cast<int>(duplicate.value);
	int error = 0;
	if (!worker_started) {
		pthread_attr_t attr;
		pthread_t thread;
		error = pthread_attr_init(&attr);
		if (!error) {
			error = pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
			if (!error)
				error = pthread_create(&thread, &attr, worker, nullptr);
			pthread_attr_destroy(&attr);
		}
		if (!error)
			worker_started = true;
	}
	if (error) {
		close(fd);
		return error;
	}

	*slot = {cb, State::queued, op, next_ticket++, fd, cb->aio_fildes, group,
		0, nullptr, 0, event, 0, 0};
	if (op != Op::sync) {
		slot->offset = cb->aio_offset;
		slot->buffer = const_cast<void *>(cb->aio_buf);
		slot->bytes = cb->aio_nbytes;
	}
	pthread_cond_signal(&changed);
	return 0;
}

int submit(struct aiocb *cb, Op op) {
	Guard guard;
	return submit_locked(cb, op, -1);
}

// A request lio_listio could not queue reports its error through
// aio_error and aio_return, if a slot is free to hold it.
void record_failure(struct aiocb *cb, int error) {
	if (find(cb))
		return;
	for (auto &r : requests)
		if (r.state == State::free) {
			r = {cb, State::done, Op::read, next_ticket++, -1, cb->aio_fildes, -1,
				0, nullptr, 0, cb->aio_sigevent, -1, error};
			r.event.sigev_notify = SIGEV_NONE;
			return;
		}
}

} // namespace

namespace belka {

static void aio_fork_prepare(sigset_t *old) {
	block_signals(old);
	pthread_mutex_lock(&lock);
}

static void aio_fork_finish(const sigset_t *old, bool child) {
	if (child) {
		for (auto &r : requests)
			r.state = State::free;
		for (auto &g : groups)
			g.used = false;
		pthread_mutex_t fresh_lock = PTHREAD_MUTEX_INITIALIZER;
		pthread_cond_t fresh_changed = PTHREAD_COND_INITIALIZER;
		lock = fresh_lock;
		changed = fresh_changed;
		worker_started = false;
	} else {
		pthread_mutex_unlock(&lock);
	}
	pthread_sigmask(SIG_SETMASK, old, nullptr);
}

} // namespace belka

namespace mlibc {

int Sysdeps<Fork>::operator()(pid_t *child) {
	sigset_t mask;
	belka::aio_fork_prepare(&mask);
	auto result = belka::sc(belka::SYS_fork1);
	belka::aio_fork_finish(&mask, !result.error && result.value2);
	if (result.error)
		return result.error;
	*child = result.value2 ? 0 : static_cast<pid_t>(result.value);
	return 0;
}

int Sysdeps<AioRead>::operator()(struct aiocb *cb) {
	return submit(cb, Op::read);
}

int Sysdeps<AioWrite>::operator()(struct aiocb *cb) {
	return submit(cb, Op::write);
}

int Sysdeps<AioFsync>::operator()(int op, struct aiocb *cb) {
	if (op != O_SYNC && op != O_DSYNC)
		return EINVAL;
	return submit(cb, Op::sync);
}

int Sysdeps<AioError>::operator()(const struct aiocb *cb, int *out) {
	Guard guard;
	auto *r = find(cb);
	if (!r)
		return EINVAL;
	*out = r->state == State::done ? r->error : EINPROGRESS;
	return 0;
}

int Sysdeps<AioReturn>::operator()(struct aiocb *cb, ssize_t *out) {
	Guard guard;
	auto *r = find(cb);
	if (!r || r->state != State::done)
		return EINVAL;
	*out = r->result;
	r->state = State::free;
	return r->error;
}

int Sysdeps<AioSuspend>::operator()(const struct aiocb *const list[],
		int count, const struct timespec *timeout) {
	struct timespec start;
	if (count < 0 || (count != 0 && !list) || (timeout &&
			(timeout->tv_sec < 0 || timeout->tv_nsec < 0 || timeout->tv_nsec >= 1000000000)))
		return EINVAL;
	if (timeout && clock_gettime(CLOCK_MONOTONIC, &start) < 0)
		return errno;

	for (;;) {
		int generation;
		{
			Guard guard;
			bool any = false;
			for (int i = 0; i < count; i++) {
				if (!list[i])
					continue;
				auto *r = find(list[i]);
				if (!r)
					return EINVAL;
				if (r->state == State::done)
					return 0;
				any = true;
			}
			if (!any)
				return 0;
			generation = __atomic_load_n(&completed, __ATOMIC_ACQUIRE);
		}

		struct timespec remaining;
		if (timeout) {
			struct timespec now;
			if (clock_gettime(CLOCK_MONOTONIC, &now) < 0)
				return errno;
			remaining.tv_sec = timeout->tv_sec - (now.tv_sec - start.tv_sec);
			remaining.tv_nsec = timeout->tv_nsec - (now.tv_nsec - start.tv_nsec);
			if (remaining.tv_nsec < 0) {
				--remaining.tv_sec;
				remaining.tv_nsec += 1000000000;
			} else if (remaining.tv_nsec >= 1000000000) {
				++remaining.tv_sec;
				remaining.tv_nsec -= 1000000000;
			}
			if (remaining.tv_sec < 0)
				return EAGAIN;
		}
		int error = sysdep<FutexWait>(&completed, generation, timeout ? &remaining : nullptr);
		if (error == ETIMEDOUT)
			return EAGAIN;
		if (error && error != EAGAIN)
			return error;
	}
}

} // namespace mlibc

namespace mlibc {

/*
 * A queued request is cancelled: done, with ECANCELED, and its
 * notification sent. A running one is not (AIO_NOTCANCELED); the worker
 * is part way through its read or write.
 */
int Sysdeps<AioCancel>::operator()(int fildes, struct aiocb *cb, int *out) {
	if (fcntl(fildes, F_GETFD) < 0)
		return errno;
	Notes notes;
	notes.count = 0;
	bool cancelled = false, running = false;
	{
		Guard guard;
		for (auto &r : requests) {
			if (r.state != State::queued && r.state != State::running)
				continue;
			if (cb ? r.key != cb : r.user_fd != fildes)
				continue;
			if (r.state == State::running) {
				running = true;
				continue;
			}
			finish(&r, -1, ECANCELED, &notes);
			cancelled = true;
		}
	}
	if (cancelled)
		post_all(notes);
	*out = running ? AIO_NOTCANCELED : cancelled ? AIO_CANCELED : AIO_ALLDONE;
	return 0;
}

/*
 * lio_listio: each entry is queued as aio_read or aio_write would queue
 * it. LIO_WAIT then waits for all of them; LIO_NOWAIT sends sevp's
 * signal when the last is done. An entry that cannot be queued makes the
 * call fail with EIO (EAGAIN if none was queued for want of room), and
 * reports its own error through aio_error.
 */
int Sysdeps<AioListio>::operator()(int mode, struct aiocb *__restrict const list[],
		int count, struct sigevent *__restrict sevp) {
	static constexpr int max_list = 64;
	if (count < 0 || count > max_list || (count != 0 && !list))
		return EINVAL;
	struct sigevent none = {};
	none.sigev_notify = SIGEV_NONE;
	const struct sigevent &event = mode == LIO_NOWAIT && sevp ? *sevp : none;
	if (!valid_event(event))
		return EINVAL;

	int queued = 0, failed = 0, again = 0, group = -1;
	{
		Guard guard;
		if (event.sigev_notify == SIGEV_SIGNAL) {
			for (int i = 0; i < 16; i++)
				if (!groups[i].used) {
					group = i;
					break;
				}
			if (group < 0)
				return EAGAIN;
			// Held by one extra count until every entry is queued.
			groups[group] = {true, 1, event};
		}
		for (int i = 0; i < count; i++) {
			struct aiocb *cb = list[i];
			if (!cb || cb->aio_lio_opcode == LIO_NOP)
				continue;
			int error;
			if (cb->aio_lio_opcode == LIO_READ || cb->aio_lio_opcode == LIO_WRITE) {
				if (group >= 0)
					groups[group].remaining++;
				error = submit_locked(cb, cb->aio_lio_opcode == LIO_READ ?
					Op::read : Op::write, group);
				if (error && group >= 0)
					groups[group].remaining--;
			} else {
				error = EINVAL;
			}
			if (!error) {
				queued++;
				continue;
			}
			failed++;
			if (error == EAGAIN)
				again++;
			record_failure(cb, error);
		}
	}
	if (group >= 0) {
		Notes notes;
		notes.count = 0;
		{
			Guard guard;
			Group &g = groups[group];
			if (--g.remaining == 0) {
				notes.event[notes.count++] = g.event;
				g.used = false;
			}
		}
		if (notes.count)
			post_all(notes);
	}

	if (mode == LIO_WAIT) {
		for (;;) {
			int generation;
			bool pending = false;
			{
				Guard guard;
				for (int i = 0; i < count && !pending; i++) {
					if (!list[i] || (list[i]->aio_lio_opcode != LIO_READ &&
							list[i]->aio_lio_opcode != LIO_WRITE))
						continue;
					auto *r = find(list[i]);
					if (r && (r->state == State::queued || r->state == State::running))
						pending = true;
				}
				generation = __atomic_load_n(&completed, __ATOMIC_ACQUIRE);
			}
			if (!pending)
				break;
			int error = sysdep<FutexWait>(&completed, generation, nullptr);
			if (error == EINTR)
				return EINTR;
			if (error && error != EAGAIN)
				return error;
		}
	}
	if (failed)
		return queued == 0 && again == failed ? EAGAIN : EIO;
	return 0;
}

} // namespace mlibc
