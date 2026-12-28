/*
 * Test-only module: probes what a host's fault handler sees on each thread,
 * by sending the thread a SIGSEGV with tgkill and recording, in a handler
 * installed with SA_ONSTACK, the value of lua_thread_blocks_others() and
 * whether the handler runs on an alternate signal stack.  A real fault
 * (anything not sent with tgkill) restores the previous handler and returns,
 * so that it faults again and is handled as usual.
 * Not installed.  Linux only; elsewhere the probes return nil.
 *
 * It also has poison_stack(), for t/thread/vararg_global_trace.lua.
 */
#ifndef _GNU_SOURCE
# define _GNU_SOURCE
#endif
#include <stdint.h>
#include "thrlua.h"   /* lua.h, lauxlib.h and the internals poison_stack uses */

/* An address that is never mapped, so that following it faults. */
#define POISON_ADDR ((uintptr_t)0x10)

/* poison_stack(n): fills n stack slots above the calling Lua function's frame
 * with references to an unmapped address, without moving the top.  This
 * stands in for stack memory that was never written: function entry clears
 * a frame, but nothing clears the slots above it.  The interpreter must
 * write such a slot before the slot is below the top, so these are never
 * read; anything that reads one faults.  The caller's own registers above
 * this call are left alone: they are part of its frame and stay valid. */
static int gctest_poison_stack(lua_State *L)
{
  int n = luaL_checkint(L, 1);
  StkId from = L->top, p, lim;
  int skip;

  if (L->ci > L->base_ci && (L->ci - 1)->top > from) {
    from = (L->ci - 1)->top;
  }
  skip = (int)(from - L->top);
  luaL_checkstack(L, skip + n + 1, "poison_stack");
  from = L->top + skip;  /* the stack may have moved */
  lim = from + n;
  for (p = from; p < lim && p < L->stack_last; p++) {
    p->value.gc = (GCheader *)POISON_ADDR;
    p->tt = LUA_TTABLE;
  }
  return 0;
}

static int xref_is_unknown(lua_State *L, uint32_t val)
{
  if ((ck_pr_load_32(&G(L)->isxref) & 3) == 1) {
    return (val & 2) == 2;
  }
  return (val & 2) == 0;
}

static int gctest_unknown_xrefs(lua_State *L)
{
  GCheader *o;
  int n = 0;

  luaC_blockcollector(L);
  TAILQ_FOREACH(o, &L->heap->objects, allocd) {
    if (xref_is_unknown(L, ck_pr_load_32(&o->xref))) {
      n++;
    }
  }
  luaC_unblockcollector(L);
  lua_pushinteger(L, n);
  return 1;
}

static int gctest_damage_heap_list(lua_State *L)
{
  GCheader *first;

  luaC_blockcollector(L);
  first = TAILQ_FIRST(&L->heap->objects);
  TAILQ_NEXT(first, allocd)->allocd.tqe_prev = NULL;
  luaC_unblockcollector(L);
  return 0;
}

/* newthreadrefs(n): makes n threads of the main state with
 * lua_newthreadref() and releases each with lua_delrefthread(), as an
 * embedding application does from its own threads. */
static int gctest_newthreadrefs(lua_State *L)
{
  lua_State *main_state = G(L)->mainthread;
  int n = luaL_checkint(L, 1);
  int i;

  for (i = 0; i < n; i++) {
    lua_State *thr = lua_newthreadref(main_state);

    lua_delrefthread(thr, main_state);
  }
  return 0;
}

/* call_on_main(f): moves f to the main state and calls it there with
 * lua_call(), from whatever state the caller runs on, such as a coroutine
 * that the main state resumed. */
static int gctest_call_on_main(lua_State *L)
{
  lua_State *main_state = G(L)->mainthread;

  luaL_checktype(L, 1, LUA_TFUNCTION);
  lua_settop(L, 1);
  lua_xmove(L, main_state, 1);
  lua_call(main_state, 0, 0);
  return 0;
}

#ifdef __linux__
#include <dirent.h>
#include <errno.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>

static struct sigaction old_sa;

/* written by the handler */
static volatile sig_atomic_t probe_hits;
static volatile sig_atomic_t probe_blocking;
static volatile sig_atomic_t probe_onstack;
static volatile long probe_altstack_size;

static pid_t my_tid(void)
{
  return (pid_t)syscall(SYS_gettid);
}

static int send_probe(pid_t tid)
{
  return (int)syscall(SYS_tgkill, getpid(), tid, SIGSEGV);
}

static void probe_handler(int sig, siginfo_t *si, void *uc)
{
  stack_t ss;

  (void)uc;
  if (si->si_code != SI_TKILL) {
    sigaction(sig, &old_sa, NULL);
    return;
  }
  if (lua_thread_blocks_others()) {
    probe_blocking++;
  }
  if (sigaltstack(NULL, &ss) == 0 && (ss.ss_flags & SS_ONSTACK)) {
    probe_onstack = 1;
    probe_altstack_size = (long)ss.ss_size;
  }
  probe_hits++;
}

static void install(void)
{
  struct sigaction sa;

  memset(&sa, 0, sizeof(sa));
  sa.sa_sigaction = probe_handler;
  sa.sa_flags = SA_SIGINFO | SA_ONSTACK | SA_RESTART;
  sigemptyset(&sa.sa_mask);
  sigaction(SIGSEGV, &sa, &old_sa);
}

static void uninstall(void)
{
  sigaction(SIGSEGV, &old_sa, NULL);
}

static void reset(void)
{
  probe_hits = 0;
  probe_blocking = 0;
  probe_onstack = 0;
  probe_altstack_size = 0;
}

static void pause_us(long us)
{
  struct timespec ts = { 0, us * 1000L };
  nanosleep(&ts, NULL);
}

/* lua_thread_blocks_others() on the calling thread */
static int gctest_blocks_others(lua_State *L)
{
  lua_pushboolean(L, lua_thread_blocks_others());
  return 1;
}

/* Probes each thread named lua-gtrace; returns a list of
 * { blocks_others = bool, onstack = bool, altstack_size = n } */
static int gctest_probe_trace_threads(lua_State *L)
{
  DIR *d = opendir("/proc/self/task");
  struct dirent *e;
  int n = 0;

  if (!d) {
    return 0;
  }
  lua_newtable(L);
  install();
  while ((e = readdir(d)) != NULL) {
    char path[64], comm[32] = "";
    FILE *f;
    pid_t tid = (pid_t)atoi(e->d_name);
    int waited;

    if (tid <= 0) {
      continue;
    }
    snprintf(path, sizeof(path), "/proc/self/task/%d/comm", (int)tid);
    f = fopen(path, "r");
    if (!f) {
      continue;
    }
    if (!fgets(comm, sizeof(comm), f)) {
      comm[0] = '\0';
    }
    fclose(f);
    if (strncmp(comm, "lua-gtrace", 10) != 0) {
      continue;
    }

    reset();
    if (send_probe(tid) != 0) {
      continue;
    }
    for (waited = 0; !probe_hits && waited < 2000; waited++) {
      pause_us(1000);
    }
    if (!probe_hits) {
      continue;
    }
    lua_newtable(L);
    lua_pushboolean(L, probe_blocking > 0);
    lua_setfield(L, -2, "blocks_others");
    lua_pushboolean(L, probe_onstack);
    lua_setfield(L, -2, "onstack");
    lua_pushnumber(L, (lua_Number)probe_altstack_size);
    lua_setfield(L, -2, "altstack_size");
    lua_rawseti(L, -2, ++n);
  }
  uninstall();
  closedir(d);
  return 1;
}

struct prober {
  pid_t target;
  volatile int stop;
};

static void *prober_thread(void *arg)
{
  struct prober *p = arg;

  while (!p->stop) {
    send_probe(p->target);
    pause_us(50);
  }
  return NULL;
}

/* Calls f() while another thread keeps probing the calling thread; returns
 * how many probes saw lua_thread_blocks_others() set, and how many ran. */
static int gctest_probe_during(lua_State *L)
{
  struct prober p;
  pthread_t thr;
  int status;

  luaL_checktype(L, 1, LUA_TFUNCTION);
  lua_settop(L, 1);
  reset();
  install();
  p.target = my_tid();
  p.stop = 0;
  if (pthread_create(&thr, NULL, prober_thread, &p) != 0) {
    uninstall();
    return luaL_error(L, "pthread_create failed");
  }
  status = lua_pcall(L, 0, 0, 0);
  p.stop = 1;
  pthread_join(thr, NULL);
  uninstall();
  if (status != 0) {
    return lua_error(L);
  }
  lua_pushinteger(L, probe_blocking);
  lua_pushinteger(L, probe_hits);
  return 2;
}

static const luaL_Reg funcs[] = {
  { "blocks_others", gctest_blocks_others },
  { "probe_trace_threads", gctest_probe_trace_threads },
  { "probe_during", gctest_probe_during },
  { "poison_stack", gctest_poison_stack },
  { "unknown_xrefs", gctest_unknown_xrefs },
  { "newthreadrefs", gctest_newthreadrefs },
  { "call_on_main", gctest_call_on_main },
  { "damage_heap_list", gctest_damage_heap_list },
  { NULL, NULL }
};
#else
static const luaL_Reg funcs[] = {
  { "poison_stack", gctest_poison_stack },
  { "unknown_xrefs", gctest_unknown_xrefs },
  { "newthreadrefs", gctest_newthreadrefs },
  { "call_on_main", gctest_call_on_main },
  { "damage_heap_list", gctest_damage_heap_list },
  { NULL, NULL }
};
#endif

int luaopen_gctest(lua_State *L)
{
  luaL_register(L, "gctest", funcs);
  return 1;
}
