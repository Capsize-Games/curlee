// SPDX-License-Identifier: Apache-2.0
//
// curlee_rt_hosted: hosted runtime for `curlee build --target hosted-c`.
//
// This is a hosted-libc runtime (stdio/stdlib/string), NOT freestanding:
// it runs on a normal OS next to the generated C, unlike runtime/rt.h.
// The generated unit bakes its capabilities through curlee_hosted_init;
// every gated builtin re-checks curlee_cap_allowed, so the CURLEE_CAPS
// environment variable can only narrow the baked set, never widen it.
//
// Determinism contract: no ambient state beyond stdin/stdout, the named
// files, and the explicit CURLEE_CAPS/CURLEE_SEED overrides. The RNG is
// the same LCG the VM uses; file/line bounds match the VM (1 MiB files,
// 4096-byte lines, 512-byte paths).
//
// Memory model: owned strings are heap buffers that live until process
// exit (no free). A hosted executable is short-lived batch/CLI shaped;
// the leak is bounded by the input sizes above, never by loop count in
// a way the fuel-bounded source program cannot already express.

#ifndef CURLEE_RT_HOSTED_H
#define CURLEE_RT_HOSTED_H

#include <stddef.h>
#include <stdint.h>

#if defined(__cplusplus)
extern "C"
{
#endif

// A Curlee String value: byte buffer plus length. `data` always points
// to `len` readable bytes followed by a NUL terminator (so `%s`-style
// uses are safe), but `len` is authoritative: content may hold NULs.
typedef struct
{
    const char* data;
    int64_t len;
} curlee_str;

#if defined(__cplusplus)
#define CURLEE_HOSTED_NORETURN [[noreturn]]
#else
#define CURLEE_HOSTED_NORETURN _Noreturn
#endif

CURLEE_HOSTED_NORETURN void curlee_panic(const char* msg);

// Bake the build-time capability set and RNG seed. Called once from
// the generated `int main` before `curlee_main` runs. `baked_caps`
// is the space-separated `--cap` set; `has_seed`/`seed` carry the
// `--seed` value (0/0 when the build baked no seed).
void curlee_hosted_init(const char* baked_caps, int has_seed,
                        unsigned long long seed);

// True when `cap` is in the baked set AND (when CURLEE_CAPS is set)
// in the environment set. Unset CURLEE_CAPS leaves the baked set
// whole; a set value narrows it.
int curlee_cap_allowed(const char* cap);

// Pure validators (unit-testable without panicking):
// 1 == valid, 0 == invalid.
int curlee_fs_path_valid(const char* path, unsigned long long len);
int curlee_tty_coords_valid(int64_t row, int64_t col);

curlee_str curlee_str_from_cstr(const char* s);
curlee_str curlee_str_concat(curlee_str a, curlee_str b);
int curlee_str_equal(curlee_str a, curlee_str b);

void curlee_print_int(int64_t v);
void curlee_print_bool(int v);
void curlee_print_str(curlee_str s);

curlee_str curlee_read_line(void);

curlee_str curlee_fs_read_text(curlee_str path);
void curlee_fs_write_text(curlee_str path, curlee_str content);

void curlee_tty_clear(void);
void curlee_tty_write_at(int64_t row, int64_t col, curlee_str text);
void curlee_tty_flush(void);

int64_t curlee_rng_next_int(int64_t max_exclusive);

#if defined(__cplusplus)
}
#endif

#endif /* CURLEE_RT_HOSTED_H */
