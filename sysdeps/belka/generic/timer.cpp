#include <errno.h>
#include <pthread.h>
#include <signal.h>
#include <stdint.h>
#include <stdlib.h>
#include <time.h>

#include <belka/syscall.hpp>
#include <mlibc/all-sysdeps.hpp>

/*
 * POSIX timers: Belka's calls 276-281. A timer_t is the kernel's id.
 * SIGEV_THREAD is a thread of libc's per timer, waiting in Belka's
 * timer_wait and calling the function once per wake; it goes when
 * timer_delete ends its wait (ECANCELED).
 */

namespace {

// timer_create's how, as the kernel's <sys/ptimer.h> has it.
constexpr int TN_NONE = 0;
constexpr int TN_SIGNAL = 1;
constexpr int TN_WAIT = 2;
constexpr int TN_IDVALUE = 0x100;

struct ThreadTimer {
	long id;
	void (*fn)(union sigval);
	union sigval value;
};

void *timer_thread(void *arg) {
	auto tt = static_cast<ThreadTimer *>(arg);
	sigset_t all;
	sigfillset(&all);
	pthread_sigmask(SIG_BLOCK, &all, nullptr);
	for (;;) {
		auto r = belka::sc(belka::SYS_timer_wait, tt->id);
		if (r.error == EINTR)
			continue;
		if (r.error)
			break;
		tt->fn(tt->value);
	}
	free(tt);
	return nullptr;
}

int thread_timer(clockid_t clk, struct sigevent *evp, timer_t *res) {
	auto tt = static_cast<ThreadTimer *>(malloc(sizeof(ThreadTimer)));
	if (!tt)
		return EAGAIN;
	auto r = belka::sc(belka::SYS_timer_create, clk, TN_WAIT, 0, nullptr);
	if (r.error) {
		free(tt);
		return r.error;
	}
	tt->id = r.value;
	tt->fn = evp->sigev_notify_function;
	tt->value = evp->sigev_value;

	pthread_attr_t attr;
	if (evp->sigev_notify_attributes)
		attr = *evp->sigev_notify_attributes;
	else
		pthread_attr_init(&attr);
	pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
	pthread_t thread;
	int e = pthread_create(&thread, &attr, timer_thread, tt);
	if (!evp->sigev_notify_attributes)
		pthread_attr_destroy(&attr);
	if (e) {
		belka::sc(belka::SYS_timer_delete, tt->id);
		free(tt);
		return EAGAIN;
	}
	*res = reinterpret_cast<timer_t>(static_cast<intptr_t>(tt->id));
	return 0;
}

long timer_id(timer_t t) {
	return static_cast<long>(reinterpret_cast<intptr_t>(t));
}

} // namespace

namespace mlibc {

int Sysdeps<TimerCreate>::operator()(clockid_t clk, struct sigevent *__restrict evp,
		timer_t *__restrict res) {
	int how, signo = 0;
	void *value = nullptr;

	if (!evp) {
		how = TN_SIGNAL | TN_IDVALUE;
		signo = SIGALRM;
	} else if (evp->sigev_notify == SIGEV_NONE) {
		how = TN_NONE;
	} else if (evp->sigev_notify == SIGEV_SIGNAL) {
		how = TN_SIGNAL;
		signo = evp->sigev_signo;
		value = evp->sigev_value.sival_ptr;
	} else if (evp->sigev_notify == SIGEV_THREAD) {
		if (!evp->sigev_notify_function)
			return EINVAL;
		return thread_timer(clk, evp, res);
	} else {
		return EINVAL;
	}
	auto r = belka::sc(belka::SYS_timer_create, clk, how, signo, value);
	if (r.error)
		return r.error;
	*res = reinterpret_cast<timer_t>(static_cast<intptr_t>(r.value));
	return 0;
}

int Sysdeps<TimerSettime>::operator()(timer_t t, int flags,
		const struct itimerspec *__restrict val, struct itimerspec *__restrict old) {
	return belka::sc(belka::SYS_timer_settime, timer_id(t), flags, val, old).error;
}

int Sysdeps<TimerGettime>::operator()(timer_t t, struct itimerspec *val) {
	return belka::sc(belka::SYS_timer_gettime, timer_id(t), val).error;
}

int Sysdeps<TimerDelete>::operator()(timer_t t) {
	return belka::sc(belka::SYS_timer_delete, timer_id(t)).error;
}

int Sysdeps<TimerGetoverrun>::operator()(timer_t t, int *out) {
	auto r = belka::sc(belka::SYS_timer_getoverrun, timer_id(t));
	if (r.error)
		return r.error;
	*out = static_cast<int>(r.value);
	return 0;
}

} // namespace mlibc
