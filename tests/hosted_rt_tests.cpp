// SPDX-License-Identifier: Apache-2.0
//
// Track D (hosted-exe IO phase-2): unit tests for the hosted
// runtime's pure helpers (runtime/rt_hosted.c).
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <string>

extern "C"
{
#include "rt_hosted.h"
}

[[noreturn]] static void fail(const std::string& msg)
{
    std::cerr << "FAIL: " << msg << "\n";
    std::exit(1);
}

static void check_path_valid()
{
    const std::pair<const char*, bool> cases[] = {
        {"a.txt", true},
        {"sub/dir/f.txt", true},
        {"a//b", true},
        {"a/", true},
        {"C:x", true},
        {"", false},
        {"/abs", false},
        {".", false},
        {"..", false},
        {"a/../b", false},
        {"a/./b", false},
        {"a/.", false},
        {"a/..", false},
        {"a\\..", true},
    };
    for (const auto& [path, valid] : cases)
    {
        const int got =
            curlee_fs_path_valid(path, (unsigned long long)strlen(path));
        if ((got != 0) != valid)
        {
            fail(std::string("path validity mismatch for '") + path + "'");
        }
    }
    if (curlee_fs_path_valid("a\0b", 3) != 0)
    {
        fail("expected interior NUL to be an invalid path");
    }
    const std::string long_path(513, 'a');
    if (curlee_fs_path_valid(long_path.c_str(), 513) != 0)
    {
        fail("expected a 513-byte path to be invalid");
    }
    if (curlee_fs_path_valid(nullptr, 0) != 0)
    {
        fail("expected a null path to be invalid");
    }
}

static void check_tty_coords()
{
    const struct
    {
        long long row;
        long long col;
        bool valid;
    } cases[] = {{0, 0, true},
                 {999, 999, true},
                 {12, 34, true},
                 {-1, 0, false},
                 {0, -1, false},
                 {1000, 0, false},
                 {0, 1000, false},
                 {-5, -5, false}};
    for (const auto& c : cases)
    {
        const int got = curlee_tty_coords_valid(c.row, c.col);
        if ((got != 0) != c.valid)
        {
            fail("tty coordinate validity mismatch");
        }
    }
}

static void check_str_ops()
{
    const curlee_str hi = curlee_str_from_cstr("hi");
    if (hi.len != 2)
    {
        fail("expected from_cstr length 2");
    }
    const curlee_str both =
        curlee_str_concat(curlee_str_from_cstr("ab"),
                          curlee_str_from_cstr("cde"));
    if (both.len != 5 || memcmp(both.data, "abcde", 5) != 0)
    {
        fail("expected concat to yield 'abcde'");
    }
    // check_str_ops owns every buffer curlee_str_concat returns (the
    // hosted executable itself never frees: bounded, short-lived). Free
    // here so the test binary stays LeakSanitizer-clean.
    std::free(const_cast<char*>(both.data));
    const curlee_str empty =
        curlee_str_concat(curlee_str_from_cstr(""),
                          curlee_str_from_cstr(""));
    if (empty.len != 0 || empty.data[0] != '\0')
    {
        fail("expected concat of empty strings to yield ''");
    }
    std::free(const_cast<char*>(empty.data));
    if (curlee_str_equal(curlee_str_from_cstr("ab"),
                         curlee_str_from_cstr("ab")) != 1)
    {
        fail("expected equal strings to compare equal");
    }
    if (curlee_str_equal(curlee_str_from_cstr("ab"),
                         curlee_str_from_cstr("ac")) != 0)
    {
        fail("expected different strings to compare unequal");
    }
    if (curlee_str_equal(curlee_str_from_cstr("ab"),
                         curlee_str_from_cstr("abc")) != 0)
    {
        fail("expected different-length strings to compare unequal");
    }
}

static void check_cap_narrowing()
{
    const char* saved = getenv("CURLEE_CAPS");
    const std::string saved_value = saved != nullptr ? saved : "";
    const bool had_saved = saved != nullptr;
    curlee_hosted_init("io.stdout fs.read", 0, 0);
    if (curlee_cap_allowed("io.stdout") != 1 ||
        curlee_cap_allowed("fs.read") != 1 ||
        curlee_cap_allowed("io.tty") != 0)
    {
        fail("expected the baked set to gate caps");
    }
    setenv("CURLEE_CAPS", "io.stdout", 1);
    if (curlee_cap_allowed("io.stdout") != 1 ||
        curlee_cap_allowed("fs.read") != 0)
    {
        fail("expected CURLEE_CAPS to narrow the baked set");
    }
    setenv("CURLEE_CAPS", "io.stdout,admin", 1);
    if (curlee_cap_allowed("admin") != 0)
    {
        fail("expected CURLEE_CAPS to never widen the baked set");
    }
    setenv("CURLEE_CAPS", "", 1);
    if (curlee_cap_allowed("io.stdout") != 0)
    {
        fail("expected an empty CURLEE_CAPS to deny everything");
    }
    if (had_saved)
    {
        setenv("CURLEE_CAPS", saved_value.c_str(), 1);
    }
    else
    {
        unsetenv("CURLEE_CAPS");
    }
}

static void check_rng_determinism()
{
    const char* saved = getenv("CURLEE_SEED");
    const std::string saved_value = saved != nullptr ? saved : "";
    const bool had_saved = saved != nullptr;
    unsetenv("CURLEE_SEED");
    curlee_hosted_init("rng.seeded", 1, 7);
    const long long first = curlee_rng_next_int(1000000);
    const long long second = curlee_rng_next_int(1000000);
    curlee_hosted_init("rng.seeded", 1, 7);
    if (curlee_rng_next_int(1000000) != first ||
        curlee_rng_next_int(1000000) != second)
    {
        fail("expected the seeded RNG to replay its sequence");
    }
    if (first != 447804 || second != 482829)
    {
        fail("expected the documented seed-7 sequence");
    }
    curlee_hosted_init("rng.seeded", 1, 8);
    if (curlee_rng_next_int(1000000) == first)
    {
        fail("expected a different seed to diverge");
    }
    setenv("CURLEE_SEED", "7", 1);
    curlee_hosted_init("rng.seeded", 0, 0);
    if (curlee_rng_next_int(1000000) != first)
    {
        fail("expected CURLEE_SEED to override the baked seed");
    }
    if (had_saved)
    {
        setenv("CURLEE_SEED", saved_value.c_str(), 1);
    }
    else
    {
        unsetenv("CURLEE_SEED");
    }
}

int main()
{
    check_path_valid();
    check_tty_coords();
    check_str_ops();
    check_cap_narrowing();
    check_rng_determinism();
    std::cout << "hosted runtime tests passed\n";
    return 0;
}
