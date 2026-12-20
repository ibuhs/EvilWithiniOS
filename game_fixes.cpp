// The Evil Within: game-specific host code.
//
// Every address belongs to the default.xex pinned in disc-manifest.json.

#include "evilwithin_pch.h"

#include <sched.h>
#include <time.h>

#include <chrono>
#include <mutex>
#include <unordered_set>

// The XDK Direct3D library waits for the GPU (ring buffer space, fences) in loops that call
// sub_8263D1A8 with a wait record (+0 device, +8 last fence seen, +12 tick count at that time). It
// pauses with 32 db16cyc instructions, checks for a GPU hang, and returns 1 to keep waiting. The pause
// translates to nothing, so a waiting thread would spin a whole core. A check that says "keep waiting"
// yields during the first millisecond of a wait, so short waits end as soon as the GPU catches up, and
// sleeps 0.1 ms at a time after that. Checks of one wait follow each other at once, so a pause of more
// than 2 ms since the last one starts a new wait.
REX_EXTERN(__imp__sub_8263D1A8);
REX_HOOK_RAW(sub_8263D1A8) {
  using Clock = std::chrono::steady_clock;
  thread_local u32 wait_record = 0;
  thread_local Clock::time_point wait_started, last_check;
  const u32 record = ctx.r3.u32;
  __imp__sub_8263D1A8(ctx, base);
  if (ctx.r3.u32 == 0) {
    return;
  }
  const auto now = Clock::now();
  if (record != wait_record || now - last_check > std::chrono::milliseconds(2)) {
    wait_record = record;
    wait_started = now;
  }
  if (now - wait_started < std::chrono::milliseconds(1)) {
    sched_yield();
  } else {
    const timespec pause = {0, 100000};
    nanosleep(&pause, nullptr);
  }
  last_check = Clock::now();
}

// How this copy of the game is stored (XTitleGetDeploymentType). The runtime answers 0, an optical disc,
// and the game then copies 4.8 GB of its packages into a save container before it starts. With 1, the
// answer of a console whose disc is installed on its hard drive, it reads the packages where they are.
// The disc image is already on fast storage here, so a second copy would only take space.
REX_EXTERN(__imp__sub_830DEA08);
REX_HOOK_RAW(sub_830DEA08) {
  const uint32_t type = ctx.r3.u32;
  __imp__sub_830DEA08(ctx, base);
  if (type && ctx.r3.u32 == 0) REX_STORE_U32(type, 1);
}

// XContentOpenPackage-style call: resolves a save to its package file and opens that. The runtime keeps a
// save as a folder and answers "not found" (XamContentResolve is not implemented). The save routine
// (sub_825B2B88) makes this call once more after everything is written and the package is closed without
// an error, only to see that it is there, closes the handle at once, and shows "There was an error saving
// your game" when the call fails. That one call gets its confirmation; the handle it receives is -1, which
// the close that follows ignores. The two other callers read sizes and dates and accept "not found".
REX_EXTERN(__imp__sub_830DE420);
REX_HOOK_RAW(sub_830DE420) {
  const bool after_save = static_cast<uint32_t>(ctx.lr) == 0x825B32F8;
  __imp__sub_830DE420(ctx, base);
  if (after_save) ctx.r3.u64 = 0;
}

namespace evilwithin {
void ResetGameFixes();
}

// Thread names. The game names threads from outside (the SetThreadName exception through
// RaiseException, sub_830E2160). In the runtime a new thread stores its own first name before
// it enters guest code; when both happen at the same moment, the same string is freed twice and the
// app aborts (seen in other ports). Names only serve debuggers, so one that arrives before the thread
// has reached its XAPI entry (sub_830ECEF0) is dropped. Thread numbers are not used twice in one start.
namespace {
std::mutex g_thread_lock;
std::unordered_set<u32> g_started_threads;
}  // namespace

REX_EXTERN(__imp__sub_830ECEF0);
REX_HOOK_RAW(sub_830ECEF0) {
  const u32 thread = REX_LOAD_U32(ctx.r13.u32 + 256);
  {
    std::lock_guard guard(g_thread_lock);
    g_started_threads.insert(REX_LOAD_U32(thread + 332));
  }
  __imp__sub_830ECEF0(ctx, base);
}

REX_EXTERN(__imp__sub_830E2160);
REX_HOOK_RAW(sub_830E2160) {
  constexpr u32 kSetThreadName = 0x406D1388;
  if (ctx.r3.u32 == kSetThreadName && ctx.r5.u32 == 4 && ctx.r6.u32 != 0 &&
      REX_LOAD_U32(ctx.r6.u32) == 0x1000) {
    const u32 target = REX_LOAD_U32(ctx.r6.u32 + 8);
    if (target != ~u32{0}) {
      std::lock_guard guard(g_thread_lock);
      if (!g_started_threads.contains(target)) {
        return;
      }
    }
  }
  __imp__sub_830E2160(ctx, base);
}

// Thread numbers begin again when the game is started a second time in one process (Xenith).
void evilwithin::ResetGameFixes() {
  std::lock_guard guard(g_thread_lock);
  g_started_threads.clear();
}
