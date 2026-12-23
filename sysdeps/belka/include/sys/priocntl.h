#ifndef _SYS_PRIOCNTL_H
#define _SYS_PRIOCNTL_H

/*
 * Belka: System V's priocntl, as the kernel's <sys/priocntl.h> has it.
 * The classes are TS (time sharing) and RT (fixed priority); SYS, the
 * kernel's, is listed but cannot be entered.
 */

#include <stdint.h>
#include <sys/procset.h>

#ifdef __cplusplus
extern "C" {
#endif

#define PC_GETCID 0
#define PC_GETCLINFO 1
#define PC_SETPARMS 2
#define PC_GETPARMS 3

#define PC_CLNULL (-1)
#define PC_CLNMSZ 16
#define PC_CLINFOSZ 8
#define PC_CLPARMSZ 8

typedef short pri_t;

typedef struct pcinfo {
	id_t pc_cid;
	char pc_clname[PC_CLNMSZ];
	int pc_clinfo[PC_CLINFOSZ];
} pcinfo_t;

typedef struct pcparms {
	id_t pc_cid;
	int pc_clparms[PC_CLPARMSZ];
} pcparms_t;

#ifndef __MLIBC_ABI_ONLY

long priocntl(idtype_t __idtype, id_t __id, int __cmd, ...);

#endif /* !__MLIBC_ABI_ONLY */

#ifdef __cplusplus
}
#endif

#endif /* _SYS_PRIOCNTL_H */
