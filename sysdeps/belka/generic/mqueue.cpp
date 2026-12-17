#include <errno.h>
#include <mqueue.h>
#include <signal.h>
#include <time.h>

#include <belka/syscall.hpp>
#include <mlibc/all-sysdeps.hpp>

/*
 * POSIX message queues: Belka's calls (269-274), kept by the kernel; a
 * queue descriptor is a file descriptor. The kernel takes relative
 * timeouts: an absolute one is measured against CLOCK_REALTIME here.
 */

namespace {

// mq_notify's how, as the kernel's <sys/mqueue.h> has it.
constexpr int MQN_REMOVE = 0;
constexpr int MQN_NONE = 1;
constexpr int MQN_SIGNAL = 2;

// The relative timeout for abstime, or nullptr for none. A tv_nsec out
// of range is passed on for the kernel to refuse, as POSIX has it, only
// if the call would wait.
const struct timespec *relative(const struct timespec *abstime, struct timespec *rel) {
	if (!abstime)
		return nullptr;
	if (abstime->tv_nsec < 0 || abstime->tv_nsec >= 1000000000) {
		rel->tv_sec = 0;
		rel->tv_nsec = -1;
		return rel;
	}
	struct timespec now;
	clock_gettime(CLOCK_REALTIME, &now);
	rel->tv_sec = abstime->tv_sec - now.tv_sec;
	rel->tv_nsec = abstime->tv_nsec - now.tv_nsec;
	if (rel->tv_nsec < 0) {
		rel->tv_nsec += 1000000000;
		rel->tv_sec--;
	}
	if (rel->tv_sec < 0) {
		rel->tv_sec = 0;
		rel->tv_nsec = 0;
	}
	return rel;
}

} // namespace

namespace mlibc {

int Sysdeps<MqOpen>::operator()(const char *name, int oflag, mode_t mode, mq_attr *attr, mqd_t *out) {
	auto r = belka::sc(belka::SYS_mq_open, name, oflag, mode, attr);
	if (r.error)
		return r.error;
	*out = static_cast<mqd_t>(r.value);
	return 0;
}

int Sysdeps<MqUnlink>::operator()(const char *name) {
	return belka::sc(belka::SYS_mq_unlink, name).error;
}

int Sysdeps<MqTimedSend>::operator()(mqd_t mqdes, const char *msg_ptr, size_t msg_len,
		unsigned msg_prio, const struct timespec *abstime) {
	struct timespec rel;
	return belka::sc(belka::SYS_mq_timedsend, mqdes, msg_ptr, msg_len, msg_prio,
			relative(abstime, &rel)).error;
}

int Sysdeps<MqTimedReceive>::operator()(mqd_t mqdes, char *msg_ptr, size_t msg_len,
		unsigned *msg_prio, const struct timespec *abstime, ssize_t *out) {
	struct timespec rel;
	auto r = belka::sc(belka::SYS_mq_timedreceive, mqdes, msg_ptr, msg_len, msg_prio,
			relative(abstime, &rel));
	if (r.error)
		return r.error;
	*out = static_cast<ssize_t>(r.value);
	return 0;
}

// SIGEV_THREAD is not offered (EINVAL): it would need a thread of
// libc's own waiting for a signal on the caller's behalf.
int Sysdeps<MqNotify>::operator()(mqd_t mqdes, const struct sigevent *sevp) {
	int how, signo = 0;
	void *value = nullptr;

	if (!sevp) {
		how = MQN_REMOVE;
	} else if (sevp->sigev_notify == SIGEV_NONE) {
		how = MQN_NONE;
	} else if (sevp->sigev_notify == SIGEV_SIGNAL) {
		how = MQN_SIGNAL;
		signo = sevp->sigev_signo;
		value = sevp->sigev_value.sival_ptr;
	} else {
		return EINVAL;
	}
	return belka::sc(belka::SYS_mq_notify, mqdes, how, signo, value).error;
}

int Sysdeps<MqGetAttr>::operator()(mqd_t mqdes, mq_attr *mqstat) {
	return belka::sc(belka::SYS_mq_getsetattr, mqdes, nullptr, mqstat).error;
}

int Sysdeps<MqSetAttr>::operator()(mqd_t mqdes, const mq_attr *mqstat, mq_attr *omqstat) {
	return belka::sc(belka::SYS_mq_getsetattr, mqdes, mqstat, omqstat).error;
}

} // namespace mlibc
