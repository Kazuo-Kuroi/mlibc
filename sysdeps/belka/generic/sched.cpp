#include <errno.h>
#include <sched.h>
#include <stdarg.h>
#include <string.h>
#include <sys/priocntl.h>
#include <sys/resource.h>
#include <sys/time.h>
#include <sys/rtpriocntl.h>
#include <sys/tspriocntl.h>

#include <belka/syscall.hpp>
#include <mlibc/all-sysdeps.hpp>

/*
 * Scheduling: System V's priocntl (112), setpriority and getpriority
 * (282, 283), and the load average (284). POSIX's sched_* functions are
 * made of priocntl: SCHED_OTHER is the TS class, SCHED_FIFO and
 * SCHED_RR the RT class with an infinite or the default quantum.
 */

namespace {

// The kernel's id types, System V's.
constexpr int K_P_PID = 0, K_P_PPID = 1, K_P_PGID = 2, K_P_SID = 3,
	K_P_CID = 4, K_P_UID = 5, K_P_GID = 6, K_P_ALL = 7;

constexpr int PC_CID_TS = 1, PC_CID_RT = 2;
constexpr int RT_MAXPRI = 55;
constexpr long FSCALE = 1 << 11;

int kernel_idtype(idtype_t t) {
	switch (t) {
	case P_PID: return K_P_PID;
	case P_PPID: return K_P_PPID;
	case P_PGID: return K_P_PGID;
	case P_SID: return K_P_SID;
	case P_CID: return K_P_CID;
	case P_UID: return K_P_UID;
	case P_GID: return K_P_GID;
	case P_ALL: return K_P_ALL;
	default: return -1;
	}
}

int getparms(pid_t pid, pcparms_t *pc) {
	pc->pc_cid = PC_CLNULL;
	return belka::sc(belka::SYS_priocntl, K_P_PID, pid ? pid : P_MYID,
			PC_GETPARMS, pc).error;
}

int setparms(pid_t pid, pcparms_t *pc) {
	return belka::sc(belka::SYS_priocntl, K_P_PID, pid ? pid : P_MYID,
			PC_SETPARMS, pc).error;
}

int policy_of(const pcparms_t *pc) {
	if (pc->pc_cid == PC_CID_TS)
		return SCHED_OTHER;
	rtparms_t rp;
	memcpy(&rp, pc->pc_clparms, sizeof(rp));
	return rp.rt_tqnsecs == RT_TQINF ? SCHED_FIFO : SCHED_RR;
}

} // namespace

long priocntl(idtype_t idtype, id_t id, int cmd, ...) {
	va_list ap;
	va_start(ap, cmd);
	void *arg = va_arg(ap, void *);
	va_end(ap);

	int kt = kernel_idtype(idtype);
	if (kt < 0 && (cmd == PC_SETPARMS || cmd == PC_GETPARMS)) {
		errno = EINVAL;
		return -1;
	}
	auto r = belka::sc(belka::SYS_priocntl, kt, static_cast<int>(id), cmd, arg);
	if (r.error) {
		errno = r.error;
		return -1;
	}
	return r.value;
}

namespace mlibc {

int Sysdeps<GetPriority>::operator()(int which, id_t who, int *value) {
	auto r = belka::sc(belka::SYS_getpriority, which, static_cast<int>(who));
	if (r.error)
		return r.error;
	*value = static_cast<int>(r.value);
	return 0;
}

int Sysdeps<SetPriority>::operator()(int which, id_t who, int prio) {
	return belka::sc(belka::SYS_setpriority, which, static_cast<int>(who), prio).error;
}

int Sysdeps<GetLoadavg>::operator()(double *samples) {
	unsigned int loads[3];
	auto r = belka::sc(belka::SYS_getloadavg, loads, 3);
	if (r.error)
		return r.error;
	for (int i = 0; i < 3; i++)
		samples[i] = static_cast<double>(loads[i]) / FSCALE;
	return 0;
}

int Sysdeps<GetMaxPriority>::operator()(int policy, int *out) {
	if (policy == SCHED_FIFO || policy == SCHED_RR)
		*out = RT_MAXPRI;
	else if (policy == SCHED_OTHER)
		*out = 0;
	else
		return EINVAL;
	return 0;
}

int Sysdeps<GetMinPriority>::operator()(int policy, int *out) {
	if (policy != SCHED_FIFO && policy != SCHED_RR && policy != SCHED_OTHER)
		return EINVAL;
	*out = 0;
	return 0;
}

int Sysdeps<GetScheduler>::operator()(pid_t pid, int *policy) {
	pcparms_t pc;
	if (int e = getparms(pid, &pc); e)
		return e;
	*policy = policy_of(&pc);
	return 0;
}

int Sysdeps<GetParam>::operator()(pid_t pid, struct sched_param *param) {
	pcparms_t pc;
	if (int e = getparms(pid, &pc); e)
		return e;
	memset(param, 0, sizeof(*param));
	if (pc.pc_cid == PC_CID_RT) {
		rtparms_t rp;
		memcpy(&rp, pc.pc_clparms, sizeof(rp));
		param->sched_priority = rp.rt_pri;
	}
	return 0;
}

int Sysdeps<SetScheduler>::operator()(pid_t pid, int policy, const struct sched_param *param) {
	pcparms_t pc;
	memset(&pc, 0, sizeof(pc));
	if (policy == SCHED_OTHER) {
		if (param->sched_priority != 0)
			return EINVAL;
		tsparms_t tp = { TS_NOCHANGE, TS_NOCHANGE };
		pc.pc_cid = PC_CID_TS;
		memcpy(pc.pc_clparms, &tp, sizeof(tp));
	} else if (policy == SCHED_FIFO || policy == SCHED_RR) {
		if (param->sched_priority < 0 || param->sched_priority > RT_MAXPRI)
			return EINVAL;
		rtparms_t rp;
		rp.rt_pri = static_cast<pri_t>(param->sched_priority);
		rp.rt_tqsecs = 0;
		rp.rt_tqnsecs = policy == SCHED_FIFO ? RT_TQINF : RT_TQDEF;
		pc.pc_cid = PC_CID_RT;
		memcpy(pc.pc_clparms, &rp, sizeof(rp));
	} else {
		return EINVAL;
	}
	return setparms(pid, &pc);
}

int Sysdeps<SetParam>::operator()(pid_t pid, const struct sched_param *param) {
	pcparms_t pc;
	if (int e = getparms(pid, &pc); e)
		return e;
	if (pc.pc_cid == PC_CID_TS)
		return param->sched_priority == 0 ? 0 : EINVAL;
	if (param->sched_priority < 0 || param->sched_priority > RT_MAXPRI)
		return EINVAL;
	rtparms_t rp;
	rp.rt_pri = static_cast<pri_t>(param->sched_priority);
	rp.rt_tqsecs = 0;
	rp.rt_tqnsecs = RT_NOCHANGE;
	memcpy(pc.pc_clparms, &rp, sizeof(rp));
	return setparms(pid, &pc);
}

} // namespace mlibc

// adjtime: the kernel's slew of the time of day.
extern "C" int adjtime(const struct timeval *delta, struct timeval *olddelta) {
	auto r = belka::sc(belka::SYS_adjtime, delta, olddelta);
	if (r.error) {
		errno = r.error;
		return -1;
	}
	return 0;
}
