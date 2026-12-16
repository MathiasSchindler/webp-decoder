#pragma once

int* webp_errno(void);
#define errno (*webp_errno())

#define ENOENT 2
#define EIO 5
#define EBADF 9
#define ENOMEM 12
#define EACCES 13
#define EINVAL 22
#define EFBIG 27
#define ENOSPC 28
#define EPIPE 32
#define ERANGE 34
#define ENOTSUP 129
#define EOVERFLOW 132
