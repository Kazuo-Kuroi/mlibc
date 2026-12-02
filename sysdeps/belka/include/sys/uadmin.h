#ifndef _SYS_UADMIN_H
#define _SYS_UADMIN_H

/*
 * uadmin(cmd, fcn, mdep), System V's call 55, as Belka's kernel has it
 * (<sys/uadmin.h> there). The numbers are System V's.
 */

#include <stdint.h>

#define A_REBOOT	1
#define A_SHUTDOWN	2
#define A_REMOUNT	4
#define A_DUMP		5
#define A_SWAPCTL	16

#define AD_HALT		0
#define AD_BOOT		1
#define AD_IBOOT	2
#define AD_POWEROFF	6

#ifdef __cplusplus
extern "C" {
#endif

int uadmin(int cmd, int fcn, uintptr_t mdep);

#ifdef __cplusplus
}
#endif

#endif /* _SYS_UADMIN_H */
