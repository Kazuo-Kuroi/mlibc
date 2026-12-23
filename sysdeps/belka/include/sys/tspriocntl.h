#ifndef _SYS_TSPRIOCNTL_H
#define _SYS_TSPRIOCNTL_H

/*
 * Belka: the TS class's information and parameters, in pcinfo_t's
 * pc_clinfo and pcparms_t's pc_clparms. ts_upri is NZERO less the nice
 * value; ts_uprilim the most it may be raised to but by the superuser.
 */

#include <sys/priocntl.h>

typedef struct tsinfo {
	pri_t ts_maxupri;
} tsinfo_t;

typedef struct tsparms {
	pri_t ts_uprilim;
	pri_t ts_upri;
} tsparms_t;

#define TS_NOCHANGE (-32768)

#endif /* _SYS_TSPRIOCNTL_H */
