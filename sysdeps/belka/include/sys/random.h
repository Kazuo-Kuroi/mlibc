
#ifndef _SYS_RANDOM_H
#define _SYS_RANDOM_H

#include <mlibc-config.h>
#include <bits/size_t.h>
#include <bits/ssize_t.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Both take from the one generator, which never blocks. */
#define GRND_NONBLOCK 0x0001
#define GRND_RANDOM 0x0002

#ifndef __MLIBC_ABI_ONLY

ssize_t getrandom(void *__buffer, size_t __max_size, unsigned int __flags);
int getentropy(void *__buffer, size_t __size);

#endif /* !__MLIBC_ABI_ONLY */

#ifdef __cplusplus
}
#endif

#endif /* _SYS_RANDOM_H */
