// The target SDK supplies sqrtf; host suites use the x86 SSE instruction so they
// remain static and libc/libm-free without approximating the game physics.
extern "C" float sqrtf(float value) { return __builtin_sqrtf(value); }
