// M0 selftest: checks the emulator facilities Route B relies on (see SPEC M0 and
// docs/status.md). Every result goes to RDebug as "SELFTEST <name> PASS|FAIL ...";
// the process exit code is the number of failed checks.

#include <e32debug.h>
#include <e32std.h>

#include <cstdint>

namespace {

using std::uint32_t;

constexpr TInt kCodeChunkSize = 0x10000;
constexpr uint32_t kSlotSize = 0x40000;
constexpr uint32_t kOriginalImageBase = 0x00100000;
constexpr uint32_t kOriginalImageEnd = 0x005CE000;

// ARM (A32) encodings. The SDK compiler targets plain ARMv6 and rejects the
// ARMv6K exclusives, so all probes run as machine code from the code chunk,
// just as relocated 3DS code will.
constexpr uint32_t kBxLr = 0xE12FFF1E;
constexpr uint32_t kMovR0R12 = 0xE1A0000C;
constexpr uint32_t kAddR2R2One = 0xE2822001;

const uint32_t kReturn42[] = {0xE3A0002A, kBxLr};      // mov r0, #42
const uint32_t kLoadWord[] = {0xE5900000, kBxLr};      // ldr r0, [r0]
const uint32_t kReadTpidruro[] = {0xEE1D0F70, kBxLr};  // mrc p15, 0, r0, c13, c0, 3

const uint32_t kExclusiveWord[] = {0xE1902F9F, kAddR2R2One, 0xE180CF92, kMovR0R12, kBxLr};
const uint32_t kExclusiveByte[] = {0xE1D02F9F, kAddR2R2One, 0xE1C0CF92, kMovR0R12, kBxLr};
const uint32_t kExclusiveHalf[] = {0xE1F02F9F, kAddR2R2One, 0xE1E0CF92, kMovR0R12, kBxLr};
// ldrexd r2, r3, [r0]; adds r2, r2, #1; adc r3, r3, #0; strexd r12, r2, r3, [r0]
const uint32_t kExclusiveDouble[] = {0xE1B02F9F, 0xE2922001, 0xE2A33000, 0xE1A0CF92, kMovR0R12, kBxLr};
// ldrex r2, [r0]; clrex; strex r12, r2, [r0]: the store must fail.
const uint32_t kExclusiveCleared[] = {0xE1902F9F, 0xF57FF01F, 0xE180CF92, kMovR0R12, kBxLr};

// Slot TLS stub: TLS base = word at (sp & ~(kSlotSize - 1)).
const uint32_t kSlotTls[] = {0xE1A0092D, 0xE1A00900, 0xE5900000, kBxLr};  // lsr/lsl #18, ldr
// Runs r0(r2) on the stack whose top is r1, then restores the original stack.
const uint32_t kCallOnStack[] = {
    0xE92D4010,  // push {r4, lr}
    0xE1A0400D,  // mov r4, sp
    0xE1A0D001,  // mov sp, r1
    0xE1A0C000,  // mov r12, r0
    0xE1A00002,  // mov r0, r2
    0xE12FFF3C,  // blx r12
    0xE1A0D004,  // mov sp, r4
    0xE8BD8010,  // pop {r4, pc}
};

typedef uint32_t (*Fn0)();
typedef uint32_t (*Fn1)(uint32_t);
typedef uint32_t (*CallOnStack)(uint32_t (*)(uint32_t), uint32_t, uint32_t);

struct CodeChunk {
  RChunk chunk;
  TUint8* base = nullptr;
  TInt used = 0;

  TInt Open() {
    const TInt err = chunk.CreateLocalCode(kCodeChunkSize, kCodeChunkSize);
    if (err == KErrNone) {
      base = chunk.Base();
    }
    return err;
  }

  template <TInt N>
  TUint8* Emit(const uint32_t (&words)[N]) {
    used = (used + 15) & ~15;
    TUint8* at = base + used;
    Mem::Copy(at, words, sizeof(words));
    used += sizeof(words);
    User::IMB_Range(at, at + sizeof(words));
    return at;
  }
};

CodeChunk gCode;
TInt gFailures = 0;

void Report(const char* name, bool pass, uint32_t detail = 0) {
  RDebug::Printf("SELFTEST %s %s 0x%08x", name, pass ? "PASS" : "FAIL", detail);
  if (!pass) {
    ++gFailures;
  }
}

void TestExecute() {
  const uint32_t value = reinterpret_cast<Fn0>(gCode.Emit(kReturn42))();
  Report("execute", value == 42, value);
}

// R7: data and code share the chunk, and code is rewritten after it ran once.
void TestDataAndRewrite() {
  uint32_t* data = reinterpret_cast<uint32_t*>(gCode.base + kCodeChunkSize - 16);
  *data = 0x13572468;
  const uint32_t loaded = reinterpret_cast<Fn1>(gCode.Emit(kLoadWord))(reinterpret_cast<uint32_t>(data));
  Report("data_in_code_chunk", loaded == 0x13572468, loaded);

  uint32_t* code = reinterpret_cast<uint32_t*>(gCode.Emit(kReturn42));
  reinterpret_cast<Fn0>(code)();
  code[0] = 0xE3A00007;  // mov r0, #7
  User::IMB_Range(code, code + 1);
  const uint32_t rewritten = reinterpret_cast<Fn0>(code)();
  Report("rewrite_after_imb", rewritten == 7, rewritten);
}

template <typename T, TInt N>
void TestExclusive(const char* name, const uint32_t (&words)[N], T initial) {
  alignas(8) static T cell;
  cell = initial;
  const uint32_t status = reinterpret_cast<Fn1>(gCode.Emit(words))(reinterpret_cast<uint32_t>(&cell));
  Report(name, status == 0 && cell == static_cast<T>(initial + 1), static_cast<uint32_t>(cell));
}

void TestExclusives() {
  TestExclusive<uint32_t>("ldrex_strex", kExclusiveWord, 0x7FFFFFFF);
  TestExclusive<std::uint8_t>("ldrexb_strexb", kExclusiveByte, 0x41);
  TestExclusive<std::uint16_t>("ldrexh_strexh", kExclusiveHalf, 0x1234);
  TestExclusive<std::uint64_t>("ldrexd_strexd", kExclusiveDouble, 0x00000001FFFFFFFFull);

  alignas(8) static uint32_t cell = 5;
  const uint32_t status = reinterpret_cast<Fn1>(gCode.Emit(kExclusiveCleared))(reinterpret_cast<uint32_t>(&cell));
  Report("clrex", status == 1 && cell == 5, status);
}

// R4: each thread runs on its own 256KB-aligned slot whose first word holds the
// thread's TLS pointer, and keeps reading it across context switches.
struct SlotJob {
  uint32_t slot_base;
  uint32_t expected;
  Fn0 tls;
  CallOnStack call;
  TInt result;
};

uint32_t OnSlot(uint32_t arg) {
  SlotJob* job = reinterpret_cast<SlotJob*>(arg);
  uint32_t mismatches = 0;
  for (TInt i = 0; i < 20; ++i) {
    if (job->tls() != job->expected) {
      ++mismatches;
    }
    User::After(1000);
  }
  return mismatches;
}

TInt SlotThread(TAny* arg) {
  SlotJob* job = static_cast<SlotJob*>(arg);
  *reinterpret_cast<uint32_t*>(job->slot_base) = job->expected;
  job->result = static_cast<TInt>(job->call(&OnSlot, job->slot_base + kSlotSize - 16, reinterpret_cast<uint32_t>(job)));
  return KErrNone;
}

void TestSlotTls() {
  RChunk slots;
  TInt err = slots.CreateLocal(3 * kSlotSize, 3 * kSlotSize);
  if (err != KErrNone) {
    Report("slot_tls", false, static_cast<uint32_t>(err));
    return;
  }
  const uint32_t first = (reinterpret_cast<uint32_t>(slots.Base()) + kSlotSize - 1) & ~(kSlotSize - 1);
  const Fn0 tls = reinterpret_cast<Fn0>(gCode.Emit(kSlotTls));
  const CallOnStack call = reinterpret_cast<CallOnStack>(gCode.Emit(kCallOnStack));
  SlotJob jobs[2] = {{first, 0xA11CE000, tls, call, -1}, {first + kSlotSize, 0xB0B00000, tls, call, -1}};

  RThread threads[2];
  TRequestStatus done[2];
  _LIT(KSlot0, "slot0");
  _LIT(KSlot1, "slot1");
  const TDesC* names[2] = {&KSlot0, &KSlot1};
  TInt started = 0;
  for (TInt i = 0; i < 2; ++i) {
    err = threads[i].Create(*names[i], SlotThread, 0x4000, nullptr, &jobs[i]);
    if (err != KErrNone) {
      break;
    }
    threads[i].Logon(done[i]);
    threads[i].Resume();
    ++started;
  }
  for (TInt i = 0; i < started; ++i) {
    User::WaitForRequest(done[i]);
    threads[i].Close();
  }
  slots.Close();
  Report("slot_tls", err == KErrNone && started == 2 && jobs[0].result == 0 && jobs[1].result == 0,
         static_cast<uint32_t>(jobs[0].result | (jobs[1].result << 16)));
}

TInt StaleReadThread(TAny* arg) {
  reinterpret_cast<Fn1>(arg)(kOriginalImageBase + 4);
  return KErrNone;
}

// The trap only reports when the emulator runs with OOT3D_TRAP_ENABLE=1; the stale
// read faults either way, so the probe runs on a thread that may die.
void TestTrap() {
  const uint32_t base = reinterpret_cast<uint32_t>(gCode.base);
  RDebug::Printf("OOT3D_TRAP base=0x%08x end=0x%08x img_end=0x%08x delta=0x%08x", base,
                 base + kCodeChunkSize, kOriginalImageEnd, base - kOriginalImageBase);

  reinterpret_cast<Fn0>(gCode.Emit(kReadTpidruro))();

  _LIT(KStale, "stale_read");
  RThread thread;
  TInt err = thread.Create(KStale, StaleReadThread, 0x2000, nullptr, gCode.Emit(kLoadWord));
  if (err == KErrNone) {
    TRequestStatus done;
    RTimer timer;
    TRequestStatus expired;
    timer.CreateLocal();
    thread.Logon(done);
    thread.Resume();
    timer.After(expired, 10000000);
    User::WaitForRequest(done, expired);
    const bool exited = done != KRequestPending;
    if (exited) {
      timer.Cancel();
      User::WaitForRequest(expired);
    } else {
      RDebug::Printf("SELFTEST stale_read stopped without exiting (debugger attached?)");
    }
    // The logon completes with the exit reason; KERN-EXEC 3 is the expected outcome.
    const bool killed = exited && done.Int() == 3;
    RDebug::Printf("SELFTEST stale_read exit logon=%d type=%d reason=0x%08x", done.Int(),
                   static_cast<TInt>(thread.ExitType()), thread.ExitReason());
    Report("stale_read_faults", killed, static_cast<uint32_t>(done.Int()));
    if (!exited) {
      thread.Kill(KErrCancel);
      User::WaitForRequest(done);
    }
    timer.Close();
    thread.Close();
  } else {
    Report("stale_read_faults", false, static_cast<uint32_t>(err));
  }

  RDebug::Printf("OOT3D_TRAP off");
}

}  // namespace

int main() {
  RDebug::Printf("SELFTEST begin");
  const TInt err = gCode.Open();
  Report("create_local_code", err == KErrNone, static_cast<uint32_t>(err));
  if (err != KErrNone) {
    return gFailures;
  }
  TestExecute();
  TestDataAndRewrite();
  TestExclusives();
  TestSlotTls();
  TestTrap();
  gCode.chunk.Close();
  RDebug::Printf("SELFTEST end failures=%d", gFailures);
  return gFailures;
}
