#ifndef _SYS_SWAP_H
#define _SYS_SWAP_H

/*
 * swapctl(cmd, arg), System V's, as Belka's kernel has it (<sys/swap.h>
 * there): uadmin(A_SWAPCTL, cmd, arg). Blocks are 512 bytes. The
 * numbers are System V's.
 */

#include <sys/types.h>

#define SC_ADD		1
#define SC_LIST		2
#define SC_REMOVE	3
#define SC_GETNSWP	4
#define SC_GETUSAGE	5

#define ST_INDEL	0x01
#define ST_NOTREADY	0x02

typedef struct swapres {
	char *sr_name;
	off_t sr_start;
	off_t sr_length;
} swapres_t;

typedef struct swapent {
	char *ste_path;
	off_t ste_start;
	off_t ste_length;
	long ste_pages;
	long ste_free;
	long ste_flags;
} swapent_t;

typedef struct swaptable {
	int swt_n;
	struct swapent swt_ent[1];
} swaptbl_t;

typedef struct swapusage {
	unsigned long stu_allocated;
	unsigned long stu_used;
	unsigned long stu_max;
} swapusage_t;

#ifdef __cplusplus
extern "C" {
#endif

int swapctl(int cmd, void *arg);

#ifdef __cplusplus
}
#endif

#endif /* _SYS_SWAP_H */
