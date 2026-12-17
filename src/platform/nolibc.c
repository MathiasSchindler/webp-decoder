#include <errno.h>
#include <limits.h>
#include <stddef.h>
#include <stdint.h>

static inline int same_word_alignment(const void* a, const void* b) {
	return (((uintptr_t)a ^ (uintptr_t)b) & (sizeof(size_t) - 1u)) == 0;
}

typedef size_t MemWord __attribute__((__may_alias__));

// LTO can lower aggregate operations to these calls after dropping unused symbols.
#define NOLIBC_MEMOP __attribute__((used))

NOLIBC_MEMOP void* memcpy(void* dst, const void* src, size_t n) {
	uint8_t* d = (uint8_t*)dst;
	const uint8_t* s = (const uint8_t*)src;

	if (same_word_alignment(d, s)) {
		while (n != 0 && ((uintptr_t)d & (sizeof(size_t) - 1u)) != 0) {
			*d++ = *s++;
			n--;
		}

		MemWord* dw = (MemWord*)d;
		const MemWord* sw = (const MemWord*)s;
		while (n >= 4u * sizeof(size_t)) {
			dw[0] = sw[0];
			dw[1] = sw[1];
			dw[2] = sw[2];
			dw[3] = sw[3];
			dw += 4;
			sw += 4;
			n -= 4u * sizeof(size_t);
		}
		while (n >= sizeof(size_t)) {
			*dw++ = *sw++;
			n -= sizeof(size_t);
		}
		d = (uint8_t*)dw;
		s = (const uint8_t*)sw;
	}

	while (n != 0) {
		*d++ = *s++;
		n--;
	}
	return dst;
}

NOLIBC_MEMOP void* memmove(void* dst, const void* src, size_t n) {
	uint8_t* d = (uint8_t*)dst;
	const uint8_t* s = (const uint8_t*)src;
	if (d == s || n == 0) return dst;

	uintptr_t du = (uintptr_t)d;
	uintptr_t su = (uintptr_t)s;
	if (du < su || du - su >= n) return memcpy(dst, src, n);

	d += n;
	s += n;
	if (same_word_alignment(d, s)) {
		while (n != 0 && ((uintptr_t)d & (sizeof(size_t) - 1u)) != 0) {
			*--d = *--s;
			n--;
		}

		MemWord* dw = (MemWord*)d;
		const MemWord* sw = (const MemWord*)s;
		while (n >= 4u * sizeof(size_t)) {
			dw -= 4;
			sw -= 4;
			dw[3] = sw[3];
			dw[2] = sw[2];
			dw[1] = sw[1];
			dw[0] = sw[0];
			n -= 4u * sizeof(size_t);
		}
		while (n >= sizeof(size_t)) {
			*--dw = *--sw;
			n -= sizeof(size_t);
		}
		d = (uint8_t*)dw;
		s = (const uint8_t*)sw;
	}

	while (n != 0) {
		*--d = *--s;
		n--;
	}
	return dst;
}

// Some system headers may rewrite memcpy/memset to fortified variants at -O.
void* __memcpy_chk(void* dst, const void* src, size_t n, size_t dstlen) {
	(void)dstlen;
	return memcpy(dst, src, n);
}

NOLIBC_MEMOP void* memset(void* dst, int c, size_t n) {
	uint8_t* d = (uint8_t*)dst;
	uint8_t v = (uint8_t)c;
	while (n != 0 && ((uintptr_t)d & (sizeof(size_t) - 1u)) != 0) {
		*d++ = v;
		n--;
	}

	size_t word = v;
	word |= word << 8;
	word |= word << 16;
#if SIZE_MAX > UINT32_MAX
	word |= word << 32;
#endif

	MemWord* dw = (MemWord*)d;
	while (n >= 8u * sizeof(size_t)) {
		dw[0] = word;
		dw[1] = word;
		dw[2] = word;
		dw[3] = word;
		dw[4] = word;
		dw[5] = word;
		dw[6] = word;
		dw[7] = word;
		dw += 8;
		n -= 8u * sizeof(size_t);
	}
	while (n >= sizeof(size_t)) {
		*dw++ = word;
		n -= sizeof(size_t);
	}
	d = (uint8_t*)dw;
	while (n != 0) {
		*d++ = v;
		n--;
	}
	return dst;
}

void* __memset_chk(void* dst, int c, size_t n, size_t dstlen) {
	(void)dstlen;
	return memset(dst, c, n);
}

NOLIBC_MEMOP int memcmp(const void* a, const void* b, size_t n) {
	const uint8_t* x = (const uint8_t*)a;
	const uint8_t* y = (const uint8_t*)b;
	for (size_t i = 0; i < n; i++) {
		if (x[i] != y[i]) return (int)x[i] - (int)y[i];
	}
	return 0;
}

#undef NOLIBC_MEMOP

size_t strlen(const char* s) {
	size_t n = 0;
	while (s && s[n]) n++;
	return n;
}

int strcmp(const char* a, const char* b) {
	while (*a && *a == *b) {
		a++;
		b++;
	}
	return (int)(unsigned char)*a - (int)(unsigned char)*b;
}

// Very small strtoul (base 10 only; sufficient for current usage).
unsigned long strtoul(const char* nptr, char** endptr, int base) {
	(void)base;
	const char* p = nptr;
	while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r') p++;
	unsigned long v = 0;
	int any = 0;
	while (*p >= '0' && *p <= '9') {
		any = 1;
		const unsigned long digit = (unsigned long)(*p - '0');
		if (v > (ULONG_MAX - digit) / 10ul) {
			errno = ERANGE;
			v = ULONG_MAX;
			do { p++; } while (*p >= '0' && *p <= '9');
			break;
		}
		v = v * 10ul + digit;
		p++;
	}
	if (!any) errno = EINVAL;
	if (endptr) *endptr = (char*)p;
	return v;
}

long strtol(const char* nptr, char** endptr, int base) {
	(void)base;
	const char* p = nptr;
	while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r') p++;
	int neg = 0;
	if (*p == '-' || *p == '+') {
		neg = (*p == '-');
		p++;
	}
	unsigned long v = strtoul(p, endptr, 10);
	if (endptr && *endptr == p) *endptr = (char*)nptr;
	const unsigned long limit = (unsigned long)LONG_MAX + (unsigned long)neg;
	if (v > limit) {
		errno = ERANGE;
		return neg ? LONG_MIN : LONG_MAX;
	}
	if (neg && v == limit) return LONG_MIN;
	return neg ? -(long)v : (long)v;
}

char* getenv(const char* name) {
	(void)name;
	return NULL;
}
