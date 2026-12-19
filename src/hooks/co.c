// See co.h.
#include "hooks/co.h"
#include <stdlib.h>
#include <stdint.h>

#define CO_STACK (1u << 20)        // the converted C nests deep (frame dispatchers, far calls)

static void (*co_fn)(void);

#if defined(_WIN32)
#include <windows.h>

static void *host_fiber, *c_fiber;

static void WINAPI fiber_main(void *p) {
  (void)p;
  co_fn();
}

bool co_ok(void) { return true; }

bool co_start(void (*fn)(void)) {
  co_fn = fn;
  if (c_fiber) return true;
  c_fiber = CreateFiber(CO_STACK, fiber_main, NULL);
  return c_fiber != NULL;
}

void co_to_c(void) {
  if (!host_fiber) {
    host_fiber = IsThreadAFiber() ? GetCurrentFiber() : ConvertThreadToFiber(NULL);
    if (!host_fiber) return;
  }
  SwitchToFiber(c_fiber);
}

void co_to_host(void) { SwitchToFiber(host_fiber); }

void co_reset(void) {
  if (c_fiber) DeleteFiber(c_fiber);
  c_fiber = CreateFiber(CO_STACK, fiber_main, NULL);
}

#elif defined(__aarch64__)
// callee-saved state of AAPCS64: x19-x30, sp, d8-d15
typedef struct { uint64_t x[12], sp, d[8]; } Ctx;
static Ctx host_ctx, c_ctx;
static uint8_t *c_stack;

void co_swap(Ctx *from, Ctx *to);
__asm__(
    ".text\n"
    ".p2align 2\n"
    ".globl co_swap\n"
    ".type co_swap, %function\n"
    "co_swap:\n"
    "  stp x19, x20, [x0, #0]\n"
    "  stp x21, x22, [x0, #16]\n"
    "  stp x23, x24, [x0, #32]\n"
    "  stp x25, x26, [x0, #48]\n"
    "  stp x27, x28, [x0, #64]\n"
    "  stp x29, x30, [x0, #80]\n"
    "  mov x9, sp\n"
    "  str x9, [x0, #96]\n"
    "  stp d8, d9, [x0, #104]\n"
    "  stp d10, d11, [x0, #120]\n"
    "  stp d12, d13, [x0, #136]\n"
    "  stp d14, d15, [x0, #152]\n"
    "  ldp x19, x20, [x1, #0]\n"
    "  ldp x21, x22, [x1, #16]\n"
    "  ldp x23, x24, [x1, #32]\n"
    "  ldp x25, x26, [x1, #48]\n"
    "  ldp x27, x28, [x1, #64]\n"
    "  ldp x29, x30, [x1, #80]\n"
    "  ldr x9, [x1, #96]\n"
    "  mov sp, x9\n"
    "  ldp d8, d9, [x1, #104]\n"
    "  ldp d10, d11, [x1, #120]\n"
    "  ldp d12, d13, [x1, #136]\n"
    "  ldp d14, d15, [x1, #152]\n"
    "  ret\n"
    ".size co_swap, .-co_swap\n");

static void co_entry(void) {
  co_fn();
  abort();                         // fn never returns
}

static void co_prime(void) {
  for (int i = 0; i < 12; i++) c_ctx.x[i] = 0;
  c_ctx.x[11] = (uint64_t)(uintptr_t)co_entry;    // x30: where the first co_swap "returns" to
  c_ctx.sp = ((uint64_t)(uintptr_t)(c_stack + CO_STACK)) & ~(uint64_t)15;
}

bool co_ok(void) { return true; }

bool co_start(void (*fn)(void)) {
  co_fn = fn;
  if (c_stack) return true;
  c_stack = malloc(CO_STACK);
  if (!c_stack) return false;
  co_prime();
  return true;
}

void co_to_c(void) { co_swap(&host_ctx, &c_ctx); }
void co_to_host(void) { co_swap(&c_ctx, &host_ctx); }
void co_reset(void) { if (c_stack) co_prime(); }

#else
bool co_ok(void) { return false; }
bool co_start(void (*fn)(void)) { (void)fn; return false; }
void co_to_c(void) {}
void co_to_host(void) {}
void co_reset(void) {}
#endif
