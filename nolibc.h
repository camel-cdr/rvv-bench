#ifndef NOLIBC_H
#define NOLIBC_H

#ifndef NOLIBC_DEFINE_ONLY

#include <limits.h>
#include <stdint.h>
#include <stddef.h>
#include <float.h>

#ifdef USE_PERF_EVENT_SLOW
#define USE_PERF_EVENT
#endif
#ifdef USE_PERF_EVENT
long nolibc_perf_event_fd = 0;
#endif

static int nolibc_init(void);

#if __riscv_xlen == 32
typedef uint32_t ux;
typedef float fx;
#else
typedef uint64_t ux;
typedef double fx;
#endif

static void print_flush(void);

/* needing to do this is so stupid */
#define SYSCALL_VREGS \
	"v0", "v1", "v2", "v3", "v4", "v5", "v6", "v7", "v8", "v9", \
	"v10", "v11", "v12", "v13", "v14", "v15", "v16", "v17", "v18", "v19", \
	"v20", "v21", "v22", "v23", "v24", "v25", "v26", "v27", "v28", "v29", \
	"v30", "v31"
#if (__clang_major__ <= 17 && __clang_major__ >= 13) || __GNUC__ == 13
# define SYSCALL_CLOBBERS "a7", "memory", SYSCALL_VREGS
#elif defined(__riscv_vector) || __clang_major__ >= 18 || __GNUC__ > 13
# define SYSCALL_CLOBBERS "a7", "memory", \
	SYSCALL_VREGS, "vl", "vtype", "vxrm", "vxsat"
#else
# define SYSCALL_CLOBBERS "a7", "memory"
#endif

#ifdef CUSTOM_HOST

#define IFHOSTED(...)

/* customize me */
static void
memwrite(void const *ptr, size_t len) { }

// static size_t /* only needed for vector-utf/bench.c */
// memread(void *ptr, size_t len) { }

int main(void);

void _start(void) {
	int x = nolibc_init();
	if (!x) x = main();
	print_flush();
	__asm__ volatile("unimp\n");
}

#elif __STDC_HOSTED__
#include <string.h>
#include <stdlib.h>
#include <stdio.h>
#if defined(__riscv) && defined(__linux__)
# include <signal.h>
# include <setjmp.h>
# include <unistd.h>
# include <linux/perf_event.h>
#endif

#define IFHOSTED(...) __VA_ARGS__

int nolibc_main(void);

static void
memwrite(void const *ptr, size_t len)
{
	fwrite(ptr, 1, len, stdout);
}

static size_t
memread(void *ptr, size_t len)
{
	return fread(ptr, 1, len, stdin);
}
int main(void) {
	int x = nolibc_init();
	if (!x) x = nolibc_main();
	print_flush();
	return x;
}
#define main nolibc_main

#else

#define IFHOSTED(...)

static void
memwrite(void const *ptr, size_t len)
{
	__asm__ (
		"mv a1, %0\n"
		"mv a2, %1\n"
		"li a0, 1\n"
		"li a7, 64\n"
		"ecall\n"
		:
		: "r"(ptr), "r"(len)
		: "a0", "a1", "a2", SYSCALL_CLOBBERS
	);
}

static size_t
memread(void *ptr, size_t len)
{
	size_t ret;
	__asm__ (
		"mv a1, %1\n"
		"mv a2, %2\n"
		"li a0, 0\n"
		"li a7, 63\n"
		"ecall\n"
		"mv %0, a0\n"
		: "=r"(ret)
		: "r"(ptr), "r"(len)
		: "a0", "a1", "a2", SYSCALL_CLOBBERS
	);
	return ret;
}

int main(void);

void _start(void) {
	int x = nolibc_init();
	if (!x) x = main();
	print_flush();
	__asm__ (
		"mv a0, %0\n"
		"li a7, 93\n"
		"ecall\n"
		:
		: "r"(x)
		: "a0", SYSCALL_CLOBBERS
	);
}

#endif

static int
nolibc_perf_event_open(void *ptr)
{
	int ret;
	__asm__ (
		"mv a0, %1\n"
		"li a1, 0\n"
		"li a2, -1\n"
		"li a3, -1\n"
		"li a4, 0\n"
		"li a7, 241\n"
		"ecall\n"
		"mv %0, a0\n"
		: "=r"(ret)
		:  "r"(ptr)
		: "a0", "a1", "a2", "a3", "a4", SYSCALL_CLOBBERS
	);
	return ret;
}

#if defined(USE_PERF_EVENT) && (IFHOSTED(1)+0 == 1)
# include <linux/perf_event.h>
# include <asm/unistd.h>
# include <unistd.h>
# include <sys/ioctl.h>
#endif

#if defined(__riscv) && defined(__linux__) && !defined(READ_MCYCLE) && !defined(USE_PERF_EVENT_SLOW) && (IFHOSTED(1)+0 == 1)
static int nolibc_cycle_fd = -1;
static int nolibc_use_perf_read = 0;
static sigjmp_buf nolibc_sigill_jmp;

static void
nolibc_sigill_handler(int sig)
{
	(void)sig;
	siglongjmp(nolibc_sigill_jmp, 1);
}

static int
nolibc_probe_rdcycle(void)
{
	struct sigaction sa = {0}, old = {0};
	volatile int trapped = 0;
	ux dummy;

	sa.sa_handler = nolibc_sigill_handler;
	sigemptyset(&sa.sa_mask);
	if (sigaction(SIGILL, &sa, &old) != 0)
		return 0;
	if (sigsetjmp(nolibc_sigill_jmp, 1) == 0) {
		__asm__ volatile ("csrr %0, cycle" : "=r"(dummy));
	} else {
		trapped = 1;
	}
	sigaction(SIGILL, &old, NULL);
	return !trapped;
}
#endif

static int
nolibc_init(void)
{
#if defined(USE_PERF_EVENT)
#if IFHOSTED(1)+0
	struct perf_event_attr pe = {0};
	pe.exclude_kernel = 1;
	pe.exclude_hv = 1;
	pe.type = PERF_TYPE_HARDWARE;
	pe.config = PERF_COUNT_HW_CPU_CYCLES;
#else
	struct nolibc_perf_event_attr {
		uint32_t type, size;
		uint64_t config, pad0[3], flags, pad1[10];
	} pe = {0};
	pe.flags = 1 << 5;
#endif
	pe.size = sizeof pe;
	nolibc_perf_event_fd = nolibc_perf_event_open(&pe);
	if (nolibc_perf_event_fd < 0) {
		memwrite("ERROR: perf_event_open failed\n", 30);
		return 1;
	}
#endif
#if defined(__riscv) && defined(__linux__) && !defined(READ_MCYCLE) && !defined(USE_PERF_EVENT_SLOW) && (IFHOSTED(1)+0 == 1)
	if (!nolibc_probe_rdcycle()) {
# if defined(USE_PERF_EVENT)
		nolibc_cycle_fd = (int)nolibc_perf_event_fd;
# else
		struct perf_event_attr pe = {0};
		pe.size = sizeof pe;
		pe.type = PERF_TYPE_HARDWARE;
		pe.config = PERF_COUNT_HW_CPU_CYCLES;
		pe.exclude_kernel = 1;
		pe.exclude_hv = 1;
		nolibc_cycle_fd = nolibc_perf_event_open(&pe);
# endif
		if (nolibc_cycle_fd < 0) {
			fprintf(stderr,
				"ERROR: user-mode rdcycle trapped SIGILL and perf_event_open failed; "
				"cannot measure CPU cycles (check kernel.perf_user_access and kernel.perf_event_paranoid)\n");
			return 1;
		}
		if (!nolibc_probe_rdcycle()) {
			nolibc_use_perf_read = 1;
			fprintf(stderr,
				"NOTE: user-mode rdcycle disabled; reading CPU cycles via perf_event_open\n");
		}
	}
#endif
	return 0;
}


/* utils */

#if defined(__x86_64__)
#include <x86intrin.h>
static inline ux rv_cycles(void) { return __rdtsc(); }
#elif !__riscv
static inline ux rv_cycles(void) { return 0; }
#elif !defined(USE_PERF_EVENT_SLOW)
static inline ux
rv_cycles(void)
{
	ux cycle;
#if defined(READ_MCYCLE)
	__asm__ volatile ("csrr %0, mcycle" : "=r"(cycle));
#else
# if defined(__linux__) && (IFHOSTED(1)+0 == 1)
	if (nolibc_use_perf_read) {
		uint64_t val = 0;
		if (read(nolibc_cycle_fd, &val, sizeof val) == (ssize_t)sizeof val)
			return (ux)val;
		return 0;
	}
# endif
	__asm__ volatile ("csrr %0, cycle" : "=r"(cycle));
#endif
	return cycle;
}
#else
uint64_t nolibc_perf_event_buf;
static ux
rv_cycles(void)
{
	uint64_t ret;
	__asm__ (
		"ld a0, nolibc_perf_event_fd\n"
		"la a1, nolibc_perf_event_buf\n"
		"li a2, 8\n"
		"li a7, 63\n"
		"ecall\n"
		"ld %0, nolibc_perf_event_buf\n"
		: "=r"(ret) :: "a0", "a1", "a2", SYSCALL_CLOBBERS
	);
	return ret;
}
#endif


static void
memswap(void *a, void *b, size_t size)
{
	unsigned char *A = (unsigned char*)a, *B = (unsigned char*)b;
	unsigned char *aEnd = A + size;
	while (A < aEnd) {
		unsigned char temp = *A;
		*A++ = *B;
		*B++ = temp;
	}
}

#if !__STDC_HOSTED__
void *
memcpy(void *restrict dest, void const *restrict src, size_t n)
{
	unsigned char *d = dest;
	unsigned char const *s = src;
	while (n--) *d++ = *s++;
	return dest;
}

void *
memset(void *dest, int c, size_t n)
{
	unsigned char *d = dest;
	while (n--) *d++ = c;
	return dest;
}

size_t
strlen(char const *str)
{
	size_t len = 0;
	while (*str++) ++len;
	return len;
}

void
qsort(void *base, size_t len, size_t size, int (*cmp)(const void *, const void *))
{
	if (len < 2) return;
	unsigned char *b = base;
	size_t pivot = len >> 1, l = 0, h = len - 1;
	for (; 1; ++l, --h) {
		while (cmp(b + l*size, b + pivot*size) < 0) ++l;
		while (cmp(b + h*size, b + pivot*size) > 0) --h;
		if (l >= h) break;
		memswap(b + l*size, b + h*size, size);
		pivot = pivot == l ? h : pivot == h ? l : pivot;
	}
	qsort(b, l, size, cmp);
	qsort(b + h * size + size, len - h - 1, size, cmp);
}
#endif

static ux
usqrt(ux y)
{
	ux L = 0, R = y + 1;
	while (L != R - 1) {
		ux M = (L + R) / 2;
		if (M * M <= y) L = M;
		else            R = M;
	}
	return L;
}

static ux
uhash(ux x)
{
#if __riscv_xlen == 32
	/* MurmurHash3 32-bit finalizer */
	x ^= x >> 16;
	x *= 0x85ebca6b;
	x ^= x >> 13;
	x *= 0xc2b2ae35;
	x ^= x >> 16;
#else
	/* splitmix64 finalizer */
	x ^= x >> 30;
	x *= 0xbf58476d1ce4e5b9U;
	x ^= x >> 27;
	x *= 0x94d049bb133111ebU;
	x ^= x >> 31;
#endif
	return x;
}

typedef struct { ux x, y, z; } URand;

#define ROTL(x,n) (((x) << (n)) | ((x) >> (8*sizeof(x) - (n))))

/* RomuTrio, see https://romu-random.org/ */
static inline ux
urand(URand *r)
{
	ux xp = r->x, yp = r->y, zp = r->z;
#if __riscv_xlen == 32
	r->x = 3323815723u * zp;
	r->y = ROTL(yp - xp, 6);
	r->z = ROTL(zp - yp, 22);
#else
	r->x = 15241094284759029579u * zp;
	r->y = ROTL(yp - xp, 12);
	r->z = ROTL(zp - yp, 44);
#endif
	return xp;
}

static inline float
urandf(URand *r) {
	uint32_t x = urand(r);
	return (x >> (32-24)) * (1.0f / (((uint32_t)1) << 24));
}

static void
memrand(URand *r, void *ptr, size_t n)
{
	unsigned char *p = (unsigned char*)ptr;
#ifdef __GNUC__
	typedef ux __attribute__((__may_alias__)) uxa;
	for (; n && (uintptr_t)p % sizeof(uxa); --n) *p++ = urand(r);
	uxa *px = (uxa*)p;
	for (; n > sizeof(ux); n -= sizeof(ux)) *px++ = urand(r);
	p = (unsigned char*)px;
#endif
	while (n--) *p++ = urand(r);
}


/* string conversions */

#if __riscv_xlen == 32
#define UXTOA_MAX 10
#else
#define UXTOA_MAX 20
#endif

static size_t
uxtoa(char *str, ux val)
{
	char buf[UXTOA_MAX], *end = buf + sizeof buf, *it = end;
	do *--it = (val % 10) + '0'; while ((val /= 10));
	val = end - it;
	memcpy(str, it, val);
	return val;
}


#define FTOA_MAX (20+9+2)

static inline size_t
ftoa(char *str, fx val, size_t prec)
{
	static const fx pow10[] = {
		1, 10, 100, 1000, 10000, 100000, 1000000,
		10000000, 100000000, 1000000000
	};
	char buf[FTOA_MAX], *end = buf + sizeof buf, *it = end;
	prec = prec > 9 ? 9 : prec;

	if (val != val) return memcpy(buf, "NaN", 3), 3;
	if (val < 0) val = -val, *--it = '-';

	ux ival = val, frac = (val-ival) * pow10[prec];
	do *--it = frac % 10 + '0'; while ((frac /= 10, --prec));
	*--it = '.';
	do *--it = ival % 10 + '0'; while ((ival /= 10));

	prec = end - it;
	memcpy(str, it, prec);
	return prec;
}


/* print API */

static char printBuffer[1024];
static char *printIt = printBuffer;
static char *const printEnd = printBuffer + sizeof printBuffer;

#define print_lit(s) print_raw(s, (sizeof s) - 1)

static void
print_flush(void)
{
	memwrite(printBuffer, printIt - printBuffer);
	printIt = printBuffer;
}

static void
print_raw(const char *s, size_t len)
{
	if ((uintptr_t)(printEnd - printIt) > len) {
		memcpy(printIt, s, len);
		printIt += len;
	} else {
		print_flush();
		memwrite(s, len);
	}
}

static void print_s(const char *s) { print_raw(s, strlen(s)); }
static void print_c(const char s) { print_raw(&s, 1); }

static void
print_u(ux val)
{
	if (printEnd - printIt < UXTOA_MAX)
		print_flush();
	printIt += uxtoa(printIt, val);
}

static void
print_h(ux val, size_t n)
{
	if ((n << 2) >= sizeof printBuffer)
		return;
	if ((size_t)(printEnd - printIt) < n)
		print_flush();
	while (n--) {
		*printIt++ = "0123456789abcdef"[(val >> (n << 2)) & 0xf];
	}
}

static void
print_b(ux val, size_t n)
{
	if (n >= sizeof printBuffer)
		return;
	if ((size_t)(printEnd - printIt) < n)
		print_flush();
	while (n--) {
		*printIt++ = ((val >> n) & 1) + '0';
	}
}

static void
print_fn(size_t prec, fx val)
{
	if (printEnd - printIt < FTOA_MAX)
		print_flush();
	printIt += ftoa(printIt, val, prec);
}

static void print_f(fx val) { print_fn(7, val); }


#define ARR_LEN(x) (sizeof x / sizeof *(x))



#define PRINT_AT_1(a,b,...) b
#define PRINT_SELECT(a,b,...) PRINT_AT_1(b,PRINT_FUNC,)
#define PRINT_LIT ,print_lit
#define PRINT_FUNC(f,...) print_##f(__VA_ARGS__)
#define PRINT_A(...) PRINT_SELECT(__VA_ARGS__,PRINT_LIT,)(__VA_ARGS__), (void)PRINT_B
#define PRINT_B(...) PRINT_SELECT(__VA_ARGS__,PRINT_LIT,)(__VA_ARGS__), (void)PRINT_A
#define print PRINT_A
static const char PRINT_A = 0, PRINT_B = 0;


#define PRINT_TEST_A(_) 1+PRINT_TEST_B
#define PRINT_TEST_B(_) 1+PRINT_TEST_A
#if PRINT_TEST_A(0)(0)(0) != 3 // if you get an error here, see below
// Your preprocessor implementation doesn't support sequence iteration,
// you can make the code compile by continuing the following pattern
# undef PRINT_B
# define PRINT_B(...)  PRINT_NEXT(__VA_ARGS__) PRINT_B1
# define PRINT_B1(...) PRINT_NEXT(__VA_ARGS__) PRINT_B2
#endif

#endif

#if __riscv_xlen == 32
#define IF64(...)
#else
#define IF64(...) __VA_ARGS__
#endif

#if __riscv_v_elen >= 64
#define IF_VE64(...) __VA_ARGS__
#else
#define IF_VE64(...)
#endif

#if __riscv_zfh >= 1000000
#define IF_F16(...) __VA_ARGS__
#else
#define IF_F16(...)
#endif

#if __riscv_zvfh >= 1000000 && IF_F16(1)+0
#define IF_VF16(...) __VA_ARGS__
#else
#define IF_VF16(...)
#endif

#if __riscv_flen == 64
#define IF_F64(...) __VA_ARGS__
#else
#define IF_F64(...)
#endif

#if __riscv_v_elen_fp == 64
#define IF_VF64(...) __VA_ARGS__
#else
#define IF_VF64(...)
#endif

#endif

