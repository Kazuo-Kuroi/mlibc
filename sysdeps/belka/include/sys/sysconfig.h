#ifndef _SYS_SYSCONFIG_H
#define _SYS_SYSCONFIG_H

/*
 * sysconfig(name), System V's call 137, as Belka's kernel has it
 * (<sys/sysconfig.h> there): sysconf()'s processor and memory counts
 * and exec's limit.
 * The names' numbers are Belka's own.
 */

#define _CONFIG_NPROC_CONF	1
#define _CONFIG_NPROC_ONLN	2
#define _CONFIG_PHYS_PAGES	3
#define _CONFIG_AVPHYS_PAGES	4
#define _CONFIG_ARG_MAX		5

#endif /* _SYS_SYSCONFIG_H */
