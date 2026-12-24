// SPDX-License-Identifier: MIT OR GPL-2.0-only
/*
 * phxctl.c — talk to PhxBringup.kext (service PhxBringup, user client 'N48N') from the command line.
 *
 *   phxctl regs <dword> [<dword> ...]     ReadRegs, absolute dword offsets (root)
 *   phxctl gc                             the GC 11.0.1 status registers of step E2 (root)
 *   phxctl smu <msg> [<arg>]              one SMU 13.0.4 message from the kext's allow-list (root, phxdebug=1)
 *   phxctl smuinfo                        TestMessage, PMFW / driver-if versions, enabled features
 *   phxctl psp status|create <off>|destroy  PSP 13.0.4 KM ring in the UMA carve-out at byte offset <off> (root, phxdebug=1)
 *   phxctl serve                          read server for a watchdog (b15_boot.sh): one process, one connection, for the
 *                                         many reads a long-running script would otherwise make one process each (root)
 * Heat (gputemp.h; root, phxdebug=1, the card started by navi31_up.sh):
 *   phxctl temps [<max C>]                temperatures, power and fan now; exit 1 = not readable, 3 = at or above <max C>
 *   phxctl idle [<s>]                     waits (15 s) until the idle card draws little power; exit 1 = it does not, 3 = hot
 *   phxctl limits                         the limits the card has of its own, from its power table
 *   phxctl guard [<max C>]                stays behind and switches the PC off when the card gets hotter than that (105),
 *                                         stops answering, or gets hot with its fan standing still. Replaces an older one.
 *                                         /var/log/phxguard.log; its reason also in /var/db/phxguard.tripped (navi31_up.sh)
 *   phxctl guard stop | status
 *
 * Absolute offsets = IP discovery segment base + Linux register offset (hardware/dumps/firebat_u6c/ip_discovery.txt):
 * GC segment 0 = 0x1260, segment 1 = 0xA000.
 */
#include <IOKit/IOKitLib.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <spawn.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <sys/sysctl.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#ifdef __APPLE__
#include <mach-o/dyld.h>
#endif
#include "gputemp.h"

#define UC_TYPE 0x4E34384Eu
#define SEL_HELLO 0
#define SEL_READREGS 2
#define SEL_DBG_SMU 100
#define SEL_DBG_PSP_RING 101
#define SEL_DBG_VRAM_READ 102
#define SEL_DBG_PSP_SUBMIT 103
#define SEL_DBG_FW_STAGE 104
#define SEL_DBG_PSP_LOADIPFW 105
#define SEL_DBG_PSP_CTL 106
#define SEL_DBG_PSP_RAW 107
#define SEL_DBG_WRITE_REG 108
#define SEL_DBG_VRAM_WRITE 109

static io_connect_t conn;

static int open_kext(void)
{
   io_service_t svc = IOServiceGetMatchingService(kIOMainPortDefault, IOServiceMatching("PhxBringup"));
   if (!svc) {
      fprintf(stderr, "PhxBringup service not found\n");
      return -1;
   }
   kern_return_t kr = IOServiceOpen(svc, mach_task_self(), UC_TYPE, &conn);
   IOObjectRelease(svc);
   if (kr) {
      fprintf(stderr, "IOServiceOpen: 0x%08x\n", kr);
      return -1;
   }
   uint64_t in[2] = {1, 0}, out[4];
   uint32_t n = 4;
   kr = IOConnectCallScalarMethod(conn, SEL_HELLO, in, 2, out, &n);
   if (kr) {
      fprintf(stderr, "Hello: 0x%08x\n", kr);
      return -1;
   }
   return 0;
}

static int read_reg(uint32_t reg, uint32_t *val)
{
   uint64_t in[3] = {reg, 1, 0xFFFFFFFFull};
   size_t sz = 4;
   kern_return_t kr = IOConnectCallMethod(conn, SEL_READREGS, in, 3, NULL, 0, NULL, NULL, val, &sz);
   return kr ? (int)kr : 0;
}

static int smu(uint32_t msg, uint32_t arg, uint32_t *resp, uint32_t *after)
{
   uint64_t in[2] = {msg, arg}, out[2] = {0, 0};
   uint32_t n = 2;
   kern_return_t kr = IOConnectCallScalarMethod(conn, SEL_DBG_SMU, in, 2, out, &n);
   *resp = (uint32_t)out[0];
   *after = (uint32_t)out[1];
   return (int)kr;
}

static const char *smu_resp_name(uint32_t r)
{
   switch (r) {
   case 0x01: return "OK";
   case 0xFF: return "Failed";
   case 0xFE: return "UnknownCmd";
   case 0xFD: return "CmdRejectedPrereq";
   case 0xFC: return "Busy";
   case 0x00: return "no response";
   default: return "?";
   }
}

static int do_smu(uint32_t msg, uint32_t arg, const char *what)   // the kernel's answer; -1 = sent, but not answered OK
{
   uint32_t resp, after;
   int kr = smu(msg, arg, &resp, &after);
   printf("smu %-22s msg 0x%02x arg 0x%08x -> kr 0x%08x resp 0x%02x (%s) out 0x%08x\n", what, msg, arg, kr, resp,
          smu_resp_name(resp), after);
   return kr ? kr : resp == 0x01 ? 0 : -1;
}

// serve: each stdin line lists items separated by blanks; the reply is one stdout line per item, in order, flushed once the
// line is done. <dword> = a register as `regs` reads it, 0x%08x (no PhxBringup connection: an empty line, as `regs` then
// prints nothing); @<name> = a string sysctl as `sysctl -n <name>` prints it, newlines as blanks (unreadable: an empty
// line). A failed register read opens a new connection and reads once more, which is what the next `regs` process would
// do (a kext reload ends the old connection). Ends at EOF on stdin.
static int reconnect(void)
{
   if (conn) {
      IOServiceClose(conn);
      conn = 0;
   }
   if (open_kext()) {
      if (conn) {
         IOServiceClose(conn);
         conn = 0;
      }
      return -1;
   }
   return 0;
}

static void serve_item(const char *t)
{
   if (t[0] == '@') {
      static char b[16384];
      size_t len = sizeof b - 1;
      if (sysctlbyname(t + 1, b, &len, NULL, 0) || len > sizeof b - 1)
         len = 0;
      b[len] = 0;
      for (char *c = b; *c; c++)
         if (*c == '\n' || *c == '\r')
            *c = ' ';
      printf("%s\n", b);
      return;
   }
   char *end;
   unsigned long reg = strtoul(t, &end, 0);
   uint32_t v = 0;
   if (end == t || *end || (!conn && reconnect())) {
      printf("\n");
      return;
   }
   if (read_reg((uint32_t)reg, &v)) {
      if (reconnect()) {
         printf("\n");
         return;
      }
      v = 0;
      read_reg((uint32_t)reg, &v);
   }
   printf("0x%08x\n", v);
}

static int serve(void)
{
   char line[4096];
   while (fgets(line, sizeof line, stdin)) {
      for (char *t = strtok(line, " \t\r\n"); t; t = strtok(NULL, " \t\r\n"))
         serve_item(t);
      fflush(stdout);
   }
   if (conn)
      IOServiceClose(conn);
   return 0;
}

// ---- the card's temperature: gputemp.h has the layouts and the rule, this is the way to the card and to the power switch
#ifndef PHX_SHUTDOWN   // tests/mock/fakecard replaces all of these: no test may switch a PC off
#define PHX_SHUTDOWN "/sbin/shutdown"
#define PHX_HALT "/sbin/halt"
#define PHX_GUARD_LOCK "/var/run/phxguard.lock"
#define PHX_GUARD_LOG "/var/log/phxguard.log"
#define PHX_GUARD_TRIPPED "/var/db/phxguard.tripped"
#define PHX_NAP nap
#define PHX_NOW now_ms
static void nap(unsigned ms)
{
   const struct timespec t = {.tv_sec = ms / 1000, .tv_nsec = (long)(ms % 1000) * 1000000};
   nanosleep(&t, NULL);
}
static uint64_t now_ms(void)
{
   struct timespec t;
   clock_gettime(CLOCK_MONOTONIC, &t);
   return (uint64_t)t.tv_sec * 1000u + (uint64_t)t.tv_nsec / 1000000u;
}
#endif
#define SMU_TABLE_OFF 0x9000000u       // where message 0x12 puts a table (PhxNativeABI.h PHX_VRAM_SMU_OFF)
#define NO_TABLE (-2)                  // answered OK, but there is no new table, or its numbers cannot be true
#define NO_DPM (-3)                    // the power controller does not manage the core clock (yet)

static int vram_read(uint32_t off, uint32_t *w, uint32_t n)
{
   int kr = 0;
   for (uint32_t i = 0; i < n && !kr; i += 256) {
      uint64_t in[2] = {off + i * 4, n - i > 256 ? 256 : n - i};
      size_t sz = in[1] * 4;
      kr = IOConnectCallMethod(conn, SEL_DBG_VRAM_READ, in, 2, NULL, 0, NULL, NULL, w + i, &sz);
   }
   return kr;
}

// One table from the SMU (TransferTableSmu2Dram). The marker goes over one of its words first, flushed as mesboot's
// hdp_flush does, so that a table of an earlier read cannot pass for a new one.
static int smu_table(uint32_t id, uint32_t mark, uint32_t *w, uint32_t n)
{
   uint64_t put[2] = {SMU_TABLE_OFF + mark, GPU_MARKER}, flush[2] = {0, 0}, out[1];
   uint32_t remap = 0, resp = 0, after = 0, one = 1;
   int kr = IOConnectCallScalarMethod(conn, SEL_DBG_VRAM_WRITE, put, 2, NULL, NULL);
   if (!kr)
      kr = read_reg(0xE4D, &remap);
   if (!kr && remap && remap != 0xFFFFFFFFu && !(remap & 3)) {
      flush[0] = remap >> 2;
      kr = IOConnectCallScalarMethod(conn, SEL_DBG_WRITE_REG, flush, 2, out, &one);
   }
   if (!kr)
      kr = smu(0x12, id, &resp, &after);
   if (!kr && resp != 1)
      kr = -1;
   return kr ? kr : vram_read(SMU_TABLE_OFF, w, n);
}

// 0, the kernel's error, -1 (not answered OK) or NO_TABLE; *r keeps the last good reading
static int read_temps(struct gpu_reading *r, int tries)
{
   int kr = NO_TABLE;
   for (int i = 0; i < tries && kr; i++) {
      uint32_t w[GPU_METRICS_WORDS];
      struct gpu_reading now;
      if (i)
         PHX_NAP(250);
      kr = smu_table(5, GPU_METRICS_MARK, w, GPU_METRICS_WORDS);
      if (!kr && !gpu_parse_metrics(w, &now))
         kr = NO_TABLE;
      if (!kr)
         *r = now;
   }
   return kr;
}

static const char *temps_text(const struct gpu_reading *r)
{
   static char b[200];
   snprintf(b, sizeof b, "hotspot %d C, edge %d C, memory %d C, board %d W, chip %d W, fan %d %% (%d rpm), busy %d %%, core %d MHz",
            r->hot, r->edge, r->mem, r->board, r->chip, r->fan, r->rpm, r->busy, r->clock);
   return b;
}

// The highest clock of the graphics core (clock 0), GPU_CLOCK_FREE = the card's own. As Linux, only once the power
// controller manages that clock (feature 1, DPM_GFXCLK). 0, the kernel's error, -1 or NO_DPM
static int limit_clock(int mhz)
{
   static bool managed;
   uint32_t resp = 0, after = 0;
   int kr = managed ? 0 : smu(0x0C, 0, &resp, &after);   // GetRunningSmuFeaturesLow
   if (!managed && !kr)
      kr = resp != 1 ? -1 : after & 2u ? 0 : NO_DPM;
   managed = !kr;
   if (!kr && mhz != GPU_CLOCK_FREE)
      mhz++;                                             // the controller rounds down: SMU_V13_SOFT_FREQ_ROUND
   if (!kr)
      kr = smu(0x1A, (uint32_t)mhz, &resp, &after);      // SetSoftMaxByFreq
   return kr ? kr : resp == 1 ? 0 : -1;
}

// Puts the brake on and looks whether the card obeys. The start-up does that before it has anything run on the card.
static int brake(void)   // 0, 1 = no effect, or the errors of the two above
{
   struct gpu_reading was, r;
   int kr = read_temps(&was, 3);
   if (!kr)
      kr = limit_clock(GPU_CLOCK_MIN);
   const uint64_t end = PHX_NOW() + 5000;
   do {
      PHX_NAP(500);
      if (!kr)
         kr = read_temps(&r, 3);
   } while (!kr && r.clock > GPU_CLOCK_MIN + 100 && PHX_NOW() < end);
   if (kr)
      return kr;
   const bool slow = r.clock <= GPU_CLOCK_MIN + 100;
   printf("brake: %s: core clock %d -> %d MHz, board %d -> %d W, hotspot %d C\n", !slow ? "NO EFFECT" : was.clock <= GPU_CLOCK_MIN + 100 ? "on, but the card was slow before" : "ok",
          was.clock, r.clock, was.board, r.board, r.hot);
   return slow ? 0 : 1;
}

static int idle(int seconds)   // 0, 1 = still at full power, 3 = too hot, or read_temps' errors
{
   struct gpu_reading r;
   const uint64_t end = PHX_NOW() + (uint64_t)seconds * 1000u;
   for (int calm = 0;;) {
      int kr = read_temps(&r, 3);
      if (kr)
         return kr;
      const bool hot = r.hot >= GPU_START_MAX_C;
      calm = gpu_is_calm(&r) ? calm + 1 : 0;
      if (hot || calm == 2 || PHX_NOW() >= end) {
         printf("idle: %s: %s\n", hot ? "TOO HOT" : calm == 2 ? "ok" : "NOT idle, the card still draws full power", temps_text(&r));
         return hot ? 3 : calm == 2 ? 0 : 1;
      }
      PHX_NAP(500);
   }
}

static void say(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void say(const char *fmt, ...)   // a line for the guard's log
{
   char when[32];
   time_t t = time(NULL);
   va_list ap;
   strftime(when, sizeof when, "%Y-%m-%d %H:%M:%S", localtime(&t));
   printf("%s ", when);
   va_start(ap, fmt);
   vprintf(fmt, ap);
   va_end(ap);
   printf("\n");
   fflush(stdout);
}

// Apple's shutdown(8) can end without shutting anything down, and still exit 0 (its log line then: "couldn't lock for
// reboot"). So it is asked again every 30 s; after two minutes the kernel is asked itself (halt -q: no launchd, but the
// disks are still written back).
static void power_off(void) __attribute__((noreturn));
static void power_off(void)
{
   extern char **environ;
   char *soft[] = {"shutdown", "-h", "now", NULL}, *hard[] = {"halt", "-q", NULL};
   signal(SIGTERM, SIG_IGN);
   for (int i = 0;; i++) {
      pid_t p;
      const int e = i < 4 ? posix_spawn(&p, PHX_SHUTDOWN, NULL, NULL, soft, environ) : posix_spawn(&p, PHX_HALT, NULL, NULL, hard, environ);
      if (e)
         say("cannot run %s: %s", i < 4 ? PHX_SHUTDOWN : PHX_HALT, strerror(e));
      fsync(1);
      PHX_NAP(30000);
      while (waitpid(-1, NULL, WNOHANG) > 0) { }
   }
}

// The guard that runs holds a lock on this file; the kernel lets go of it however the guard ends, and says whose it is.
static pid_t guard_pid(int fd)   // 0 = none runs
{
   struct flock l = {.l_type = F_WRLCK, .l_whence = SEEK_SET};
   return fd >= 0 && !fcntl(fd, F_GETLK, &l) && l.l_type != F_UNLCK ? l.l_pid : 0;
}

static int guard_lock(void)   // ends the guard that runs, if any, and takes its place
{
   const int fd = open(PHX_GUARD_LOCK, O_RDWR | O_CREAT | O_NOFOLLOW, 0644);
   for (int i = 0; fd >= 0 && i < 100; i++) {   // up to 10 s: a silent SMU keeps the old one in the kernel for 4
      struct flock l = {.l_type = F_WRLCK, .l_whence = SEEK_SET};
      if (!fcntl(fd, F_SETLK, &l))
         return fd;
      const pid_t p = guard_pid(fd);
      if (p > 1)
         kill(p, SIGTERM);
      PHX_NAP(100);
   }
   if (fd >= 0)
      close(fd);
   return -1;
}

// For the next boot: while this note is there, navi31_up.sh does not start the card. Otherwise the boot service would start
// it again at once, and with a dead fan the PC would go off a few minutes after every boot.
static void leave_note(const char *why, const struct gpu_reading *r)
{
   FILE *f = fopen(PHX_GUARD_TRIPPED, "w");
   char when[32];
   time_t t = time(NULL);
   strftime(when, sizeof when, "%Y-%m-%d %H:%M:%S", localtime(&t));
   if (!f || fprintf(f, "%s, %s. Last reading: %s\n", when, why, temps_text(r)) < 0 || fflush(f) || fsync(fileno(f)))
      say("cannot write %s: %s", PHX_GUARD_TRIPPED, strerror(errno));
   if (f)
      fclose(f);
}

static volatile sig_atomic_t guard_told_to_stop;
static void on_term(int sig)
{
   (void)sig;
   guard_told_to_stop = 1;
}

// One look at the brake after a reading; the log gets its start, every further 250 MHz and its end.
static void guard_brake(struct gpu_brake *b, int max, const struct gpu_reading *r)
{
   static int lowest;
   static uint64_t start;
   static bool broken;
   const int mhz = gpu_brake_step(b, max, r, PHX_NOW());
   if (mhz == b->mhz)
      return;
   const int kr = limit_clock(mhz);
   b->since = PHX_NOW();
   if (kr) {
      if (!broken)
         say("the brake does NOT work: the card did not take a core clock limit of %d MHz (%d)", mhz, kr);
      broken = true;
      return;
   }
   if (mhz == GPU_CLOCK_FREE) {
      if (lowest)
         say("brake off after %d s, the lowest limit was %d MHz: %s", (int)((b->since - start) / 1000), lowest, temps_text(r));
      lowest = 0;
   } else if (!lowest || mhz <= lowest - 250 || (mhz == GPU_CLOCK_MIN && lowest > mhz)) {
      if (!lowest)
         start = b->since;
      lowest = mhz;
      say("brake: core clock at most %d MHz: %s", mhz, temps_text(r));
   }
   b->mhz = mhz;
   broken = false;
}

// The guard itself, in a session of its own. stdout = the pipe to the phxctl that started it, stderr = the log.
static int guard_run(int max, bool slow)
{
   struct gpu_guard g = {.max = max};
   struct gpu_brake b = {.slow = slow};
   struct gpu_reading r;
   char why[120];
   signal(SIGPIPE, SIG_IGN);
   signal(SIGHUP, SIG_IGN);
   if (open_kext() || read_temps(&r, 5)) {
      printf("guard: NOT running, the card's temperature cannot be read\n");
      return 1;
   }
   if (guard_lock() < 0) {
      printf("guard: NOT running, cannot take over from the one that runs (%s)\n", PHX_GUARD_LOCK);
      return 1;
   }
   signal(SIGTERM, on_term);
   setpriority(PRIO_PROCESS, 0, -10);
   char from[40] = "at once";
   if (!slow)
      snprintf(from, sizeof from, "from %d C (memory %d C)", max - GPU_BRAKE_C, max - GPU_BRAKE_MEM_C);
   printf("guard: on, the card slows down %s, the PC goes off at %d C. Now: %s\n", from, max, temps_text(&r));
   fflush(stdout);
   dup2(2, 1);   // the starter has all it waits for
   say("on, limit %d C, slows down %s: %s", max, from, temps_text(&r));
   for (int top = r.hot; !guard_told_to_stop;) {
      const bool got = !read_temps(&r, 1), was_silent = g.silent_reads >= GPU_SILENT_READS;
      const enum gpu_next next = gpu_guard_step(&g, got ? &r : NULL, PHX_NOW(), why, sizeof why);
      if (next == GPU_OFF) {
         say("SWITCHING THE PC OFF: %s. Last reading: %s", why, temps_text(&r));
         leave_note(why, &r);
         if (got)            // macOS takes a while to go down; a card that is silent would only cost four seconds more
            limit_clock(GPU_CLOCK_MIN);
         power_off();
      }
      if (got)
         guard_brake(&b, max, &r);
      if (got && r.hot >= top + 5) {
         top = r.hot;
         say("new maximum: %s", temps_text(&r));
      }
      if (got && was_silent)
         say("the card answers again: %s", temps_text(&r));
      if (!got && g.silent_reads == GPU_SILENT_READS)
         say("the card does not answer. Before: %s", temps_text(&r));
      PHX_NAP(next == GPU_CLOSER ? 250 : 1000);
   }
   if (b.mhz && b.mhz != GPU_CLOCK_FREE)   // the next guard takes it from there; without one the card stays slow, and cool
      say("told to stop; the core clock stays at %d MHz at most", b.mhz);
   else
      say("told to stop");
   return 0;
}

static const char *own_path(void)
{
   static char p[1024];
#ifdef __APPLE__
   uint32_t n = sizeof p;
   return _NSGetExecutablePath(p, &n) ? NULL : p;
#else
   const ssize_t n = readlink("/proc/self/exe", p, sizeof p - 1);
   return n < 0 ? NULL : p;
#endif
}

static int guard(int argc, char **argv)
{
   const char *arg = argc >= 3 ? argv[2] : "";
   if (!strcmp(arg, "status")) {
      const pid_t p = guard_pid(open(PHX_GUARD_LOCK, O_RDONLY | O_NOFOLLOW));
      p ? printf("guard: running, pid %d\n", (int)p) : printf("guard: not running\n");
      return p ? 0 : 1;
   }
   if (!strcmp(arg, "stop")) {
      const bool ran = guard_pid(open(PHX_GUARD_LOCK, O_RDONLY | O_NOFOLLOW)) != 0;
      const bool off = guard_lock() >= 0;
      printf("guard: %s\n", !off ? "cannot stop it" : ran ? "stopped" : "was not running");
      return off ? 0 : 1;
   }
   const int max = *arg ? atoi(arg) : GPU_MAX_C;
   if (!gpu_between(max, 50, 108)) {   // 108 = where the card's memory slows itself down
      fprintf(stderr, "phxctl guard: the limit is a temperature from 50 to 108 C\n");
      return 2;
   }
   const bool slow = argc >= 4 && !strcmp(argv[3], "slow");
   if (argc >= 5 && !strcmp(argv[4], "run"))
      return guard_run(max, slow);
   // A process of its own, started afresh: IOKit does not work in a child that only forked, and with setsid nothing that
   // ends the start-up script, its terminal or the boot service ends the guard.
   const char *self = own_path();
   char limit[8], text[400];
   int fd[2], null = open("/dev/null", O_RDWR), log = open(PHX_GUARD_LOG, O_WRONLY | O_CREAT | O_APPEND | O_NOFOLLOW, 0644);
   snprintf(limit, sizeof limit, "%d", max);
   if (!self || null < 0 || log < 0 || pipe(fd)) {
      perror("phxctl guard");
      return 1;
   }
   const pid_t p = fork();
   if (!p) {
      setsid();
      dup2(null, 0);
      dup2(fd[1], 1);
      dup2(log, 2);
      for (int i = 3; i < 1024; i++)
         close(i);
      execl(self, "phxctl", "guard", limit, slow ? "slow" : "-", "run", (char *)NULL);
      _exit(1);
   }
   close(fd[1]);
   size_t n = 0;
   for (struct pollfd w = {.fd = fd[0], .events = POLLIN}; p > 0 && n < sizeof text - 1 && poll(&w, 1, 60000) > 0;) {
      const ssize_t got = read(fd[0], text + n, sizeof text - 1 - n);
      if (got <= 0)
         break;
      n += (size_t)got;
   }
   text[n] = 0;
   if (n)
      printf("%s", text);
   else
      printf("guard: NOT running, it did not start (%s)\n", PHX_GUARD_LOG);
   return strncmp(text, "guard: on,", 10) ? 1 : 0;
}

struct named_reg {
   const char *name;
   uint32_t reg;
};

static const struct named_reg gc_regs[] = {
   {"GRBM_STATUS", 0x1260 + 0x0da4},
   {"GRBM_STATUS2", 0x1260 + 0x0da2},
   {"GRBM_STATUS_SE0", 0x1260 + 0x0da5},
   {"CP_STAT", 0x1260 + 0x0f40},
   {"GB_ADDR_CONFIG", 0x1260 + 0x13de},
   {"CC_GC_SHADER_ARRAY_CONFIG", 0x1260 + 0x100f},
   {"GC_USER_SHADER_ARRAY_CONFIG", 0xA000 + 0x5b90},
   {"RLC_CNTL", 0xA000 + 0x4c00},
   {"RLC_STAT", 0xA000 + 0x4c04},
   {"RLC_GPM_STAT", 0xA000 + 0x4e6b},
   {"RLC_RLCS_BOOTLOAD_STATUS", 0xA000 + 0x4e82},
   {"CP_ME_CNTL", 0xA000 + 0x0803},
   {"CP_MEC_RS64_CNTL", 0xA000 + 0x2904},
   {"CP_MES_CNTL", 0xA000 + 0x2807},
   {"CP_RB0_CNTL", 0x1260 + 0x1de1},
   {"SDMA0_STATUS_REG", 0x1260 + 0x0025},
   {"SDMA0_F32_CNTL", 0xA000 + 0x589a},
};

// Something that did not happen ends with exit 1 and a line on stderr (it used to exit 0, and the scripts went on).
static int failed(const char *what, kern_return_t kr)
{
   if (kr == kIOReturnNotPermitted)
      fprintf(stderr, "phxctl %s: refused by the kext, nothing was sent (sysctl debug.phxregguard has the card guard's reason)\n", what);
   else if (kr == -1)
      fprintf(stderr, "phxctl %s: the power controller did not answer OK\n", what);
   else if (kr == NO_TABLE)
      fprintf(stderr, "phxctl %s: the power controller answered, but its table is missing or its numbers cannot be true\n", what);
   else if (kr == NO_DPM)
      fprintf(stderr, "phxctl %s: the power controller does not manage the core clock: was the card started?\n", what);
   else
      fprintf(stderr, "phxctl %s: failed, kr 0x%08x\n", what, kr);
   IOServiceClose(conn);
   return 1;
}

int main(int argc, char **argv)
{
   if (argc < 2) {
      fprintf(stderr, "usage: phxctl regs <dword>... | gc | smu <msg> [arg] | smuinfo | "
                      "psp status|create <off>|destroy | vram <off> [count] | serve | "
                      "temps [max C] | idle [s] | limits | brake [off] | guard [max C [slow]]|stop|status\n");
      return 2;
   }
   if (!strcmp(argv[1], "guard"))
      return guard(argc, argv);
   if (open_kext())
      return 1;

   if (!strcmp(argv[1], "regs")) {
      kern_return_t bad = 0;
      for (int i = 2; i < argc; i++) {
         uint32_t reg = (uint32_t)strtoul(argv[i], NULL, 0), v = 0;
         int kr = read_reg(reg, &v);
         printf("0x%05x: %s0x%08x\n", reg, kr ? "(error) " : "", v);
         if (kr)
            bad = kr;
      }
      if (bad)
         return failed("regs", bad);
   } else if (!strcmp(argv[1], "gc")) {
      for (size_t i = 0; i < sizeof(gc_regs) / sizeof(gc_regs[0]); i++) {
         uint32_t v = 0;
         int kr = read_reg(gc_regs[i].reg, &v);
         printf("%-28s 0x%05x: ", gc_regs[i].name, gc_regs[i].reg);
         if (kr)
            printf("error 0x%08x\n", kr);
         else
            printf("0x%08x\n", v);
      }
   } else if (!strcmp(argv[1], "smu") && argc >= 3) {
      kern_return_t kr = do_smu((uint32_t)strtoul(argv[2], NULL, 0), argc >= 4 ? (uint32_t)strtoul(argv[3], NULL, 0) : 0, "");
      if (kr)
         return failed("smu", kr);
   } else if (!strcmp(argv[1], "psp") && argc >= 3) {
      uint64_t op = !strcmp(argv[2], "create") ? 1 : !strcmp(argv[2], "destroy") ? 2 : 3;
      uint64_t in[2] = {op, argc >= 4 ? strtoull(argv[3], NULL, 0) : 0}, out[4] = {0, 0, 0, 0};
      uint32_t n = 4;
      kern_return_t kr = IOConnectCallScalarMethod(conn, SEL_DBG_PSP_RING, in, 2, out, &n);
      printf("psp %s -> kr 0x%08x  C2PMSG_64 0x%08x  ring MC 0x%llx  region-zero %llu  wptr 0x%llx\n", argv[2], kr,
             (uint32_t)out[0], (unsigned long long)out[1], (unsigned long long)out[2], (unsigned long long)out[3]);
      if (kr)
         return failed("psp", kr);
   } else if (!strcmp(argv[1], "vram") && argc >= 3) {
      uint32_t off = (uint32_t)strtoul(argv[2], NULL, 0);
      uint32_t count = argc >= 4 ? (uint32_t)strtoul(argv[3], NULL, 0) : 8;
      if (count < 1 || count > 256)
         count = 8;
      uint64_t in[2] = {off, count};
      uint32_t buf[256];
      size_t sz = count * 4;
      kern_return_t kr = IOConnectCallMethod(conn, SEL_DBG_VRAM_READ, in, 2, NULL, 0, NULL, NULL, buf, &sz);
      if (kr) {
         printf("vram read error 0x%08x\n", kr);
         return failed("vram", kr);
      } else {
         for (uint32_t i = 0; i < count; i++) {
            if (i % 8 == 0)
               printf("\nvram+0x%08x:", off + i * 4);
            printf(" %08x", buf[i]);
         }
         printf("\n");
      }
   } else if (!strcmp(argv[1], "submit") && argc >= 3) {
      uint64_t in[1] = {strtoull(argv[2], NULL, 0)}, out[4] = {0, 0, 0, 0};
      uint32_t n = 4;
      kern_return_t kr = IOConnectCallScalarMethod(conn, SEL_DBG_PSP_SUBMIT, in, 1, out, &n);
      printf("submit cmd 0x%llx -> kr 0x%08x  resp.status 0x%08x  fence %llu us  uresp 0x%08x 0x%08x\n",
             (unsigned long long)in[0], kr, (uint32_t)out[0], (unsigned long long)out[1], (uint32_t)out[2],
             (uint32_t)out[3]);
      if (kr)
         return failed("submit", kr);
   } else if (!strcmp(argv[1], "tmr")) {
      uint64_t in[2] = {1, argc >= 3 ? strtoull(argv[2], NULL, 0) : 0}, out[4] = {0, 0, 0, 0};
      uint32_t n = 4;
      kern_return_t kr = IOConnectCallScalarMethod(conn, SEL_DBG_PSP_CTL, in, 2, out, &n);
      printf("tmr (size 0x%llx) -> kr 0x%08x  status 0x%08x  %llu us\n", (unsigned long long)in[1], kr,
             (uint32_t)out[0], (unsigned long long)out[1]);
      if (kr)
         return failed("tmr", kr);
   } else if (!strcmp(argv[1], "autoload")) {
      uint64_t in[2] = {2, 0}, out[4] = {0, 0, 0, 0};
      uint32_t n = 4;
      kern_return_t kr = IOConnectCallScalarMethod(conn, SEL_DBG_PSP_CTL, in, 2, out, &n);
      printf("autoload -> kr 0x%08x  status 0x%08x  %llu us\n", kr, (uint32_t)out[0], (unsigned long long)out[1]);
      if (kr)
         return failed("autoload", kr);
   } else if (!strcmp(argv[1], "loadfw") && argc >= 7) {
      const char *path = argv[2];
      uint32_t foff = (uint32_t)strtoul(argv[3], NULL, 0), size = (uint32_t)strtoul(argv[4], NULL, 0),
               fwtype = (uint32_t)strtoul(argv[5], NULL, 0), bufoff = (uint32_t)strtoul(argv[6], NULL, 0);
      FILE *f = fopen(path, "rb");
      if (!f) {
         perror("open");
         return 1;
      }
      if (fseek(f, foff, SEEK_SET) != 0) {
         perror("seek");
         fclose(f);
         return 1;
      }
      uint8_t buf[4096];
      uint32_t staged = 0;
      while (staged < size) {
         uint32_t chunk = size - staged > 4096 ? 4096 : size - staged;
         size_t got = fread(buf, 1, chunk, f);
         if (got == 0)
            break;
         uint64_t in[1] = {bufoff + staged};
         kern_return_t kr = IOConnectCallMethod(conn, SEL_DBG_FW_STAGE, in, 1, buf, got, NULL, NULL, NULL, NULL);
         if (kr) {
            printf("stage @0x%x err 0x%08x\n", bufoff + staged, kr);
            fclose(f);
            return 1;
         }
         staged += (uint32_t)got;
      }
      fclose(f);
      if (staged != size) {   // a file cut short: Linux would not load it either
         fprintf(stderr, "phxctl %s: %s has %u of the %u bytes at 0x%x: nothing was sent\n", argv[1], path, staged, size, foff);
         IOServiceClose(conn);
         return 1;
      }
      uint64_t lin[3] = {fwtype, bufoff, staged}, out[4] = {0, 0, 0, 0};
      uint32_t n = 4;
      kern_return_t kr = IOConnectCallScalarMethod(conn, SEL_DBG_PSP_LOADIPFW, lin, 3, out, &n);
      printf("loadfw %s[0x%x:+%u] fwtype %u @fwbuf+0x%x -> kr 0x%08x  status 0x%08x  %llu us  fw_addr 0x%08x%08x\n",
             path, foff, staged, fwtype, bufoff, kr, (uint32_t)out[0], (unsigned long long)out[1], (uint32_t)out[3],
             (uint32_t)out[2]);
      if (kr)
         return failed("loadfw", kr);
   } else if (!strcmp(argv[1], "stage") && argc >= 6) {
      const char *path = argv[2];
      uint32_t foff = (uint32_t)strtoul(argv[3], NULL, 0), size = (uint32_t)strtoul(argv[4], NULL, 0),
               bufoff = (uint32_t)strtoul(argv[5], NULL, 0);
      FILE *f = fopen(path, "rb");
      if (!f || fseek(f, foff, SEEK_SET) != 0) {
         perror("open/seek");
         return 1;
      }
      uint8_t buf[4096];
      uint32_t staged = 0;
      while (staged < size) {
         uint32_t chunk = size - staged > 4096 ? 4096 : size - staged;
         size_t got = fread(buf, 1, chunk, f);
         if (got == 0)
            break;
         uint64_t in[1] = {bufoff + staged};
         kern_return_t kr = IOConnectCallMethod(conn, SEL_DBG_FW_STAGE, in, 1, buf, got, NULL, NULL, NULL, NULL);
         if (kr) {
            printf("stage @0x%x err 0x%08x\n", bufoff + staged, kr);
            fclose(f);
            return 1;
         }
         staged += (uint32_t)got;
      }
      fclose(f);
      if (staged != size) {   // a file cut short: Linux would not load it either
         fprintf(stderr, "phxctl %s: %s has %u of the %u bytes at 0x%x: nothing was sent\n", argv[1], path, staged, size, foff);
         IOServiceClose(conn);
         return 1;
      }
      printf("staged %s[0x%x:+%u] @fwbuf+0x%x\n", path, foff, staged, bufoff);
   } else if (!strcmp(argv[1], "wreg") && argc >= 4) {
      uint64_t in[2] = {strtoull(argv[2], NULL, 0), strtoull(argv[3], NULL, 0)}, out[1] = {0};
      uint32_t n = 1;
      kern_return_t kr = IOConnectCallScalarMethod(conn, SEL_DBG_WRITE_REG, in, 2, out, &n);
      printf("wreg 0x%llx = 0x%llx -> kr 0x%08x  readback 0x%08x\n", (unsigned long long)in[0],
             (unsigned long long)in[1], kr, (uint32_t)out[0]);
      if (kr)
         return failed("wreg", kr);
   } else if (!strcmp(argv[1], "vramw") && argc >= 4) {
      uint64_t in[2] = {strtoull(argv[2], NULL, 0), strtoull(argv[3], NULL, 0)};
      kern_return_t kr = IOConnectCallScalarMethod(conn, SEL_DBG_VRAM_WRITE, in, 2, NULL, NULL);
      printf("vramw +0x%llx = 0x%llx -> kr 0x%08x\n", (unsigned long long)in[0], (unsigned long long)in[1], kr);
      if (kr)
         return failed("vramw", kr);
   } else if (!strcmp(argv[1], "pte") && argc >= 6) {
      // pte <tableoff> <n> <pa> <flags>: flat PTE array, pte[i] = (pa + i*4096) | flags
      uint64_t toff = strtoull(argv[2], NULL, 0), cnt = strtoull(argv[3], NULL, 0);
      uint64_t pa = strtoull(argv[4], NULL, 0), fl = strtoull(argv[5], NULL, 0);
      kern_return_t kr = 0;
      for (uint64_t i = 0; i < cnt && !kr; i++) {
         uint64_t v = (pa + i * 4096) | fl;
         uint64_t lo[2] = {toff + i * 8, v & 0xffffffffu}, hi[2] = {toff + i * 8 + 4, v >> 32};
         kr = IOConnectCallScalarMethod(conn, SEL_DBG_VRAM_WRITE, lo, 2, NULL, NULL);
         if (!kr) kr = IOConnectCallScalarMethod(conn, SEL_DBG_VRAM_WRITE, hi, 2, NULL, NULL);
      }
      printf("pte table+0x%llx n=%llu pa=0x%llx flags=0x%llx -> kr 0x%08x\n", (unsigned long long)toff,
             (unsigned long long)cnt, (unsigned long long)pa, (unsigned long long)fl, kr);
   } else if (!strcmp(argv[1], "raw") && argc >= 3) {
      uint64_t in[7] = {0, 0, 0, 0, 0, 0, 0}, out[4] = {0, 0, 0, 0};
      in[0] = strtoull(argv[2], NULL, 0);
      for (int i = 3; i < argc && i < 9; i++)
         in[i - 2] = strtoull(argv[i], NULL, 0);
      uint32_t n = 4;
      kern_return_t kr = IOConnectCallScalarMethod(conn, SEL_DBG_PSP_RAW, in, 7, out, &n);
      printf("raw cmd 0x%llx -> kr 0x%08x  status 0x%08x  %llu us  resp 0x%08x 0x%08x\n",
             (unsigned long long)in[0], kr, (uint32_t)out[0], (unsigned long long)out[1], (uint32_t)out[2],
             (uint32_t)out[3]);
      if (kr)
         return failed("raw", kr);
   } else if (!strcmp(argv[1], "serve")) {
      return serve();
   } else if (!strcmp(argv[1], "temps")) {
      struct gpu_reading r;
      const int kr = read_temps(&r, 3), max = argc >= 3 ? atoi(argv[2]) : 1000;
      if (kr)
         return failed("temps", kr);
      const bool hot = r.hot >= max || r.mem >= max;
      printf("temps: %s%s\n", hot ? "TOO HOT: " : "", temps_text(&r));
      if (hot)
         return 3;
   } else if (!strcmp(argv[1], "idle")) {
      const int kr = idle(argc >= 3 ? atoi(argv[2]) : 15);
      return kr < 0 || kr > 3 ? failed("idle", kr) : kr;
   } else if (!strcmp(argv[1], "brake")) {
      const bool off = argc >= 3 && !strcmp(argv[2], "off");
      const int kr = off ? limit_clock(GPU_CLOCK_FREE) : brake();
      if (kr && kr != 1)
         return failed("brake", kr);
      if (off)
         printf("brake: off\n");
      return kr;
   } else if (!strcmp(argv[1], "limits")) {
      static uint32_t w[GPU_LIMITS_WORDS];
      struct gpu_limits l;
      const int kr = smu_table(1, GPU_LIMITS_MARK, w, GPU_LIMITS_WORDS);
      if (kr)
         return failed("limits", kr);
      const bool known = gpu_parse_limits(w, &l);
      printf("limits: %sthe card slows itself down at hotspot %d C, memory %d C; its firmware switches it off at %d C, its "
             "hardware at %d C, the driver should at %d C; fan from %d C, %d W\n", known ? "" : "NOT AS EXPECTED: ",
             l.hot, l.mem, l.firm, l.hard, l.soft, l.fan_start, l.watts);
   } else if (!strcmp(argv[1], "smuinfo")) {
      // navi31: SMU 13.0.0 ids (smu_v13_0_0_ppsmc.h); 0x12 is TransferTableSmu2Dram here
      do_smu(0x01, 0x1234, "TestMessage");
      do_smu(0x02, 0, "GetSmuVersion");
      do_smu(0x03, 0, "GetDriverIfVersion");
      do_smu(0x0C, 0, "GetRunningSmuFeaturesLow");
      do_smu(0x0D, 0, "GetRunningSmuFeaturesHigh");
   } else {
      fprintf(stderr, "unknown command\n");
      return 2;
   }
   IOServiceClose(conn);
   return 0;
}
