#ifndef _SYS_RTPRIOCNTL_H
#define _SYS_RTPRIOCNTL_H

/*
 * Belka: the RT class's information and parameters. An infinite quantum
 * (RT_TQINF) is SCHED_FIFO; any other is the system's slice, SCHED_RR.
 */

#include <sys/priocntl.h>

typedef struct rtinfo {
	pri_t rt_maxpri;
} rtinfo_t;

typedef struct rtparms {
	pri_t rt_pri;
	unsigned int rt_tqsecs;
	int rt_tqnsecs;
} rtparms_t;

#define RT_NOCHANGE (-1)
#define RT_TQINF (-2)
#define RT_TQDEF (-3)

#endif /* _SYS_RTPRIOCNTL_H */
