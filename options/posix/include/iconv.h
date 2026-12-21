
#ifndef _ICONV_H
#define _ICONV_H

#include <mlibc-config.h>
#include <bits/size_t.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef void *iconv_t;

#ifndef __MLIBC_ABI_ONLY

iconv_t iconv_open(const char *__to, const char *__from);
size_t iconv(iconv_t __cd, char **__restrict __in, size_t *__restrict __in_left,
		char **__restrict __out, size_t *__restrict __out_left);
int iconv_close(iconv_t __cd);

#endif /* !__MLIBC_ABI_ONLY */

#ifdef __cplusplus
}
#endif

#endif /* _ICONV_H */
