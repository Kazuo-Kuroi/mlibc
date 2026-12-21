
#ifndef _MLIBC_BSD_STDLIB_H
#define _MLIBC_BSD_STDLIB_H

#ifdef __cplusplus
extern "C" {
#endif

#include <mlibc-config.h>
#include <bits/size_t.h>
#include <stdint.h>

#ifndef __MLIBC_ABI_ONLY

#if defined(_DEFAULT_SOURCE)
int getloadavg(double *__loadavg, int __count);

uint32_t arc4random(void);
uint32_t arc4random_uniform(uint32_t __bound);
void arc4random_buf(void *__buffer, size_t __size);
long long strtonum(const char *__string, long long __min, long long __max,
		const char **__error);
#endif

#endif /* !__MLIBC_ABI_ONLY */

#ifdef __cplusplus
}
#endif

#endif /* _MLIBC_BSD_STDLIB_H */

