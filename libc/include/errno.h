/* SPDX-License-Identifier: MPL-2.0 */
#ifndef PRIME_LIBC_ERRNO_H
#define PRIME_LIBC_ERRNO_H

#include "_prime_libc.h"

_PRIME_LIBC_BEGIN
extern int errno;
_PRIME_LIBC_END

#define EPERM   1
#define ENOENT  2
#define EIO     5
#define EBADF   9
#define ENOMEM  12
#define EACCES  13
#define EEXIST  17
#define EINVAL  22
#define ENOSPC  28
#define EDOM    33
#define ERANGE  34
#define ENOSYS  38
#define EILSEQ  84

#endif
