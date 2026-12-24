/* SPDX-License-Identifier: MIT */
/* dcx_env.c: the clock (virtual on the simulated card, the real one otherwise), messages, counted ASSERTs (WARN_ON) of DC */
#include "dcx.h"
#include <time.h>

FILE *dcx_logf;
struct dcx_opts dcx_opt;
static uint64_t now_ns = 1000000000ull;	/* 1 s after "boot" */

bool dcx_real_time;
void (*dcx_on_dmub)(struct dmub_srv *srv);
void *(*dcx_alloc)(size_t size, uint64_t *mc);
void *dcx_vram_alloc(size_t size, uint64_t *mc) { return dcx_alloc(size, mc); }

static uint64_t clock_ns(void)
{
	struct timespec t;

	clock_gettime(CLOCK_MONOTONIC, &t);
	return (uint64_t)t.tv_sec * 1000000000ull + (uint64_t)t.tv_nsec;
}
static void wait_ns(uint64_t ns)	/* never shorter: hardware needs these */
{
	const uint64_t end = clock_ns() + ns;

	if (ns >= 2000000) {
		struct timespec t = {(time_t)(ns / 1000000000ull), (long)(ns % 1000000000ull)};
		while (nanosleep(&t, &t) && errno == EINTR) ;
	}
	while (clock_ns() < end) ;
}
uint64_t dcx_time_ns(void) { return dcx_real_time ? clock_ns() : now_ns; }
void dcx_time_advance(uint64_t ns)
{
	if (dcx_real_time)
		wait_ns(ns);
	else
		now_ns += ns;
}
void dcx_delay_ns(uint64_t ns, const char *func, int line)
{
	dcx_time_advance(ns);
	if (dcx_opt.log_reads && ns >= 1000)
		dcx_ev('U', "%llu us\t%s:%d", (unsigned long long)(ns / 1000), func, line);
}

void dcx_log(int level, const char *func, int line, const char *fmt, ...)
{
	static const char *const lv[] = {"error", "warn", "info", "debug"};
	char b[1024];
	va_list ap;
	size_t n;

	if (level >= DCX_LOG_DBG && !dcx_opt.log_debug)
		return;
	va_start(ap, fmt);
	vsnprintf(b, sizeof(b), fmt, ap);
	va_end(ap);
	n = strlen(b);
	while (n && (b[n - 1] == '\n' || b[n - 1] == ' '))
		b[--n] = 0;
	for (char *c = b; *c; c++)
		if (*c == '\n')
			*c = '|';
	dcx_ev('M', "%s\t%s\t%s:%d", lv[level], b, func, line);
	if (level <= DCX_LOG_WARN && !dcx_opt.quiet)
		fprintf(stderr, "%s: %s (%s:%d)\n", lv[level], b, func, line);
}

struct warn_site { const char *file, *func, *expr; int line; unsigned n; };
static struct warn_site sites[256];
static unsigned nsites, total;

int dcx_warn_on(const char *file, const char *func, int line, const char *expr)
{
	unsigned i;
	const char *base = strrchr(file, '/');

	total++;
	for (i = 0; i < nsites; i++)
		if (sites[i].line == line && !strcmp(sites[i].file, file))
			break;
	if (i == nsites && nsites < ARRAY_SIZE(sites)) {
		sites[nsites++] = (struct warn_site){file, func, expr, line, 0};
		dcx_ev('A', "ASSERT %s\t%s:%d %s", expr, base ? base + 1 : file, line, func);
		if (!dcx_opt.quiet)
			fprintf(stderr, "ASSERT/WARN_ON(%s) %s:%d %s\n", expr, base ? base + 1 : file, line, func);
	}
	if (i < nsites)
		sites[i].n++;
	return 1;
}
unsigned dcx_warn_total(void) { return total; }
void dcx_warn_report(FILE *f)
{
	for (unsigned i = 0; i < nsites; i++) {
		const char *base = strrchr(sites[i].file, '/');
		fprintf(f, "# WARN_ON %ux %s:%d %s (%s)\n", sites[i].n, base ? base + 1 : sites[i].file, sites[i].line,
			sites[i].func, sites[i].expr);
	}
}
