/* SPDX-License-Identifier: MIT */
/*
 * dcx_regs.c: the register access functions Display Core calls, and the ordered log of everything it does.
 *
 * Log lines, tab separated; the first column is the kind:
 *   P  phase name
 *   W  time_us  dword  name  value  mask  kind  function:line
 *        kind rmw = REG_UPDATE (read, change the fields in mask, write back), set = REG_SET (whole register, mask = the
 *        fields named by the driver, the rest is what the driver passed as start value, normally 0), raw = plain write
 *   R  the same without mask and kind (only with -r)
 *   L  time_us  dword  name  mask  wanted  result  tries x delay  function:line      a REG_WAIT; result ok / forced / timeout
 *   D  time_us  DMUB inbox command: 16 dwords, then a decoded text
 *   G  time_us  DMUB GPINT value
 *   S  time_us  display -> SMU message (DAL mailbox): id, argument, answer, text
 *   X  time_us  AUX transaction (DPCD or I2C over AUX)
 *   I  time_us  DC_I2C transaction
 *   A  an ASSERT / WARN_ON of DC that fired (first time per place)
 *   M  a message of DC
 */
#include "dcx.h"
#include "dm_services.h"
#include "dc.h"

const struct dcx_backend *dcx_be;

struct regname { uint32_t a; const char *n; };
static const struct regname names[] = {
#include "dcx_regnames.inc"
};
const char *dcx_regname(uint32_t a)
{
	size_t lo = 0, hi = ARRAY_SIZE(names);
	static char b[4][24];
	static unsigned k;

	while (lo < hi) {
		size_t m = (lo + hi) / 2;
		if (names[m].a == a)
			return names[m].n;
		if (names[m].a < a)
			lo = m + 1;
		else
			hi = m;
	}
	k = (k + 1) & 3;
	snprintf(b[k], sizeof(b[k]), "REG_0x%05x", a);
	return b[k];
}

void dcx_ev(char kind, const char *fmt, ...)
{
	va_list ap;

	if (!dcx_logf)
		return;
	fprintf(dcx_logf, "%c\t%llu.%03llu\t", kind, (unsigned long long)(dcx_time_ns() / 1000),
		(unsigned long long)(dcx_time_ns() % 1000));
	va_start(ap, fmt);
	vfprintf(dcx_logf, fmt, ap);
	va_end(ap);
	fputc('\n', dcx_logf);
}
void dcx_phase(const char *fmt, ...)
{
	va_list ap;

	if (!dcx_logf)
		return;
	fputs("P\t", dcx_logf);
	va_start(ap, fmt);
	vfprintf(dcx_logf, fmt, ap);
	va_end(ap);
	fputc('\n', dcx_logf);
}

static const char *site_func = "";
static int site_line;
void dcx_site(const char *func, int line) { site_func = func; site_line = line; }

static void log_write(uint32_t a, uint32_t v, uint32_t mask, const char *kind, const char *func, int line)
{
	dcx_ev('W', "0x%05x\t%s\t0x%08x\t0x%08x\t%s\t%s:%d", a, dcx_regname(a), v, mask, kind, func, line);
}

uint32_t dm_read_reg_func(const struct dc_context *ctx, uint32_t address, const char *func_name)
{
	uint32_t v = dcx_be->read(address);

	if (ctx && ctx->perf_trace)
		ctx->perf_trace->read_count++;
	if (dcx_opt.log_reads)
		dcx_ev('R', "0x%05x\t%s\t0x%08x\t%s", address, dcx_regname(address), v, func_name);
	return v;
}
void dm_write_reg_func(const struct dc_context *ctx, uint32_t address, uint32_t value, const char *func_name)
{
	if (ctx && ctx->perf_trace)
		ctx->perf_trace->write_count++;
	log_write(address, value, 0xffffffffu, "raw", func_name, 0);
	dcx_be->write(address, value);
}
/* the writes of dc_helper.c, with the mask of the fields being written (shim/include/dcx_hook_helper.h) */
void dcx_write_reg_mask(const struct dc_context *ctx, uint32_t address, uint32_t value, uint32_t mask, const char *func)
{
	const bool upd = !strcmp(func, "generic_reg_update_ex"), set = !strcmp(func, "generic_reg_set_ex");

	if (ctx && ctx->perf_trace)
		ctx->perf_trace->write_count++;
	log_write(address, value, mask, upd ? "rmw" : set ? "set" : "raw", upd || set ? site_func : func, upd || set ? site_line : 0);
	dcx_be->write(address, value);
}

/* AMD's generic_reg_wait() between two notes for the back end and the log */
void dcx_reg_wait(const struct dc_context *ctx, uint32_t addr, uint32_t shift, uint32_t mask, uint32_t cond,
		  unsigned int delay_us, unsigned int tries, const char *func, int line)
{
	const uint32_t want = (cond << shift) & mask;
	const uint64_t t0 = dcx_time_ns();
	const int forced = dcx_be->wait_hint ? dcx_be->wait_hint(addr, mask, want) : 0;
	uint32_t v;

	generic_reg_wait(ctx, addr, shift, mask, cond, delay_us, tries, func, line);
	v = dcx_be->peek(addr);
	dcx_ev('L', "0x%05x\t%s\t0x%08x\t0x%08x\t%s\t%u x %u us, %llu us\t%s:%d", addr, dcx_regname(addr), mask, want,
	       (v & mask) == want ? (forced ? "forced" : "ok") : "timeout-or-changed", tries, delay_us,
	       (unsigned long long)((dcx_time_ns() - t0) / 1000), func, line);
}
