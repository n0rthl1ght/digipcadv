// Host shim for libc-free tests: the kernel enters _start with a 16-byte
// aligned stack, but the SysV ABI expects rsp % 16 == 8 at function entry, so
// the stack is realigned before calling run(). Without this, aligned SSE spills
// fault. Also provides the few string helpers GCC may emit calls to.
#include <cstdint>

extern "C" int run_tests();

extern "C" void* memset(void* dst, int value, unsigned long n) {
  auto* p = static_cast<unsigned char*>(dst);
  for (unsigned long i = 0; i < n; ++i) p[i] = static_cast<unsigned char>(value);
  return dst;
}

extern "C" void* memcpy(void* dst, const void* src, unsigned long n) {
  auto* d = static_cast<unsigned char*>(dst);
  const auto* s = static_cast<const unsigned char*>(src);
  for (unsigned long i = 0; i < n; ++i) d[i] = s[i];
  return dst;
}

extern "C" void* memmove(void* dst, const void* src, unsigned long n) {
  auto* d = static_cast<unsigned char*>(dst);
  const auto* s = static_cast<const unsigned char*>(src);
  if (d < s) { for (unsigned long i = 0; i < n; ++i) d[i] = s[i]; }
  else { for (unsigned long i = n; i > 0; --i) d[i - 1] = s[i - 1]; }
  return dst;
}

// LinkTransport is an interface, so its virtual destructor makes the compiler
// emit a call to the sized delete. These tests never allocate, so the operators
// exist only to satisfy the linker.
void operator delete(void*) noexcept {}
void operator delete(void*, unsigned long) noexcept {}

// A failing check must be visible. The process exit status is only eight bits, so
// returning a bitmask silently turned every check at bit 8 and above into a pass
// -- a suite could fail and still exit 0. The mask is written out instead, and
// the exit code only says "something failed".
extern "C" void host_note_failure(unsigned int bit) {
  char buf[24];
  unsigned len = 0;
  const char* pre = "FAIL bit ";
  while (*pre != '\0') buf[len++] = *pre++;
  char digits[12];
  int count = 0;
  if (bit == 0) digits[count++] = '0';
  while (bit > 0) {
    digits[count++] = static_cast<char>('0' + (bit % 10));
    bit /= 10;
  }
  while (count > 0) buf[len++] = digits[--count];
  buf[len++] = '\n';
  asm volatile("syscall" :: "a"(1), "D"(1), "S"(buf), "d"(len) : "rcx", "r11", "memory");
}

extern "C" void _start() {
  asm volatile("andq $-16, %%rsp" ::: "memory");
  const long code = run_tests();
  asm volatile("syscall" :: "a"(60), "D"(code));
  for (;;) {}
}
