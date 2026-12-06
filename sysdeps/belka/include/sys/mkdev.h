#ifndef _SYS_MKDEV_H
#define _SYS_MKDEV_H

/*
 * Device numbers, with System V's names, as Belka's kernel makes them
 * (<sys/mkdev.h> there): the major number in the high 32 bits of a
 * dev_t, the minor in the low 32. Not the Linux encoding of
 * <bits/sysmacros.h>.
 */

#include <sys/types.h>

#define makedev(maj, min) \
	((dev_t)(((unsigned long long int)(unsigned int)(maj) << 32) \
	    | (unsigned int)(min)))
#define major(dev) ((unsigned int)((unsigned long long int)(dev) >> 32))
#define minor(dev) ((unsigned int)(dev))

#endif /* _SYS_MKDEV_H */
