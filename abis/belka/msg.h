#ifndef _ABIBITS_MSG_H
#define _ABIBITS_MSG_H

/* Belka: System V message queues, as the kernel's <sys/msg.h> has them. */

#include <sys/ipc.h>
#include <bits/ansi/time_t.h>
#include <bits/types.h>
#include <abi-bits/pid_t.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef unsigned long msgqnum_t;
typedef unsigned long msglen_t;

struct msqid_ds {
	struct ipc_perm msg_perm;
	msgqnum_t msg_qnum;
	msglen_t msg_qbytes;
	msglen_t msg_cbytes;
	pid_t msg_lspid;
	pid_t msg_lrpid;
	time_t msg_stime;
	time_t msg_rtime;
	time_t msg_ctime;
	long __pad[4];
};

#define MSG_NOERROR 0010000

#ifdef __cplusplus
}
#endif

#endif /* _ABIBITS_MSG_H */
