#include <abi-bits/fcntl.h>
#include <abi-bits/mode_t.h>
#include <bits/ensure.h>
#include <mlibc/all-sysdeps.hpp>
#include <mqueue.h>
#include <stdarg.h>
#include <unistd.h>

int mq_getattr(mqd_t mqdes, struct mq_attr *mqstat) {
	if (int e = mlibc::sysdep_or_enosys<MqGetAttr>(mqdes, mqstat); e) {
		errno = e;
		return -1;
	}
	return 0;
}

int mq_setattr(mqd_t mqdes, const mq_attr *__restrict__ mqstat, mq_attr *__restrict__ omqstat) {
	if (int e = mlibc::sysdep_or_enosys<MqSetAttr>(mqdes, mqstat, omqstat); e) {
		errno = e;
		return -1;
	}
	return 0;
}

int mq_unlink(const char *name) {
	// Implementation-define behavior, but we follow linux in removing leading slashes.
	if (name[0] == '/')
		name++;

	if (int e = mlibc::sysdep_or_enosys<MqUnlink>(name); e) {
		errno = e;
		return -1;
	}
	return 0;
}

mqd_t mq_open(const char *name, int flags, ...) {
	mode_t mode = 0;
	mq_attr *attr = nullptr;

	// Implementation-define behavior, but we follow linux in removing leading slashes.
	if (name[0] == '/')
		name++;

	if (flags & O_CREAT) {
		va_list ap;
		va_start(ap, flags);
		mode = va_arg(ap, mode_t);
		attr = va_arg(ap, mq_attr *);
		va_end(ap);
	}

	mqd_t out = 0;
	if (int e = mlibc::sysdep_or_enosys<MqOpen>(name, flags, mode, attr, &out); e) {
		errno = e;
		return -1;
	}
	return out;
}

ssize_t mq_receive(mqd_t mqdes, char *msg_ptr, size_t msg_len, unsigned int *msg_prio) {
	if constexpr (mlibc::IsImplemented<MqTimedReceive>)
		return mq_timedreceive(mqdes, msg_ptr, msg_len, msg_prio, nullptr);
	if (int e = mlibc::sysdep_or_enosys<MqReceive>(mqdes, msg_ptr, msg_len, msg_prio); e) {
		errno = e;
		return -1;
	}
	return 0;
}

ssize_t mq_timedreceive(mqd_t mqdes, char *__restrict__ msg_ptr, size_t msg_len,
		unsigned int *__restrict__ msg_prio, const struct timespec *__restrict__ abstime) {
	ssize_t out = 0;
	if (int e = mlibc::sysdep_or_enosys<MqTimedReceive>(mqdes, msg_ptr, msg_len, msg_prio,
			abstime, &out); e) {
		errno = e;
		return -1;
	}
	return out;
}

int mq_send(mqd_t mqdes, const char *msg_ptr, size_t msg_len, unsigned int msg_prio) {
	return mq_timedsend(mqdes, msg_ptr, msg_len, msg_prio, nullptr);
}

int mq_timedsend(mqd_t mqdes, const char *msg_ptr, size_t msg_len, unsigned int msg_prio,
		const struct timespec *abstime) {
	if (int e = mlibc::sysdep_or_enosys<MqTimedSend>(mqdes, msg_ptr, msg_len, msg_prio,
			abstime); e) {
		errno = e;
		return -1;
	}
	return 0;
}

int mq_notify(mqd_t mqdes, const struct sigevent *sevp) {
	if (int e = mlibc::sysdep_or_enosys<MqNotify>(mqdes, sevp); e) {
		errno = e;
		return -1;
	}
	return 0;
}

// A queue descriptor is a file descriptor on the systems mlibc runs on.
int mq_close(mqd_t mqdes) {
	return close(mqdes);
}
