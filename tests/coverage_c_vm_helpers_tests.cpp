// SPDX-License-Identifier: Apache-2.0
// Worker C rank 11: src/vm/vm_helpers.h direct helper coverage.
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <string>

#include "../src/vm/vm_helpers.h"

namespace vm = curlee::vm;
namespace vmd = curlee::vm::vm_detail;

static void fail(const std::string& msg)
{
    std::cerr << "FAIL: " << msg << "\n";
    std::exit(1);
}
static void expect(bool cond, const char* what)
{
    if (!cond) fail(what);
}
static void expect_str(const char* got, const char* want, const char* what)
{
    if (std::string(got ? got : "") != want) fail(what);
}

static void check_div_and_shift()
{
    expect_str(vm::div_error(false, 1, 0), "divide by zero", "div zero");
    expect_str(vm::div_error(true, 1, 0), "modulo by zero", "mod zero");
    const auto min = std::numeric_limits<std::int64_t>::min();
    expect_str(vm::div_error(false, min, -1),
               "integer division overflow", "div overflow");
    expect_str(vm::div_error(true, min, -1),
               "integer modulo overflow", "mod overflow");
    expect(vm::div_error(false, 10, 3) == nullptr, "div ok");
    expect(vm::div_error(true, min, 1) == nullptr, "mod ok");
    expect(vm::integer_kind_mismatch(vm::Value::int_v(1),
                                     vm::Value::bool_v(true)),
           "kind mismatch bool");
    expect(!vm::integer_kind_mismatch(vm::Value::int_v(1),
                                      vm::Value::int_v(2)),
           "kind match int");
    expect(vm::invalid_shift_count(-1), "shift negative");
    expect(vm::invalid_shift_count(64), "shift 64");
    expect(!vm::invalid_shift_count(0), "shift 0");
    expect(!vm::invalid_shift_count(63), "shift 63");
}

static void check_profile()
{
    vm::VmResult result;
    vm::record_success_fuel_profile(result, 100, 37);
    expect(result.profile.steps == 63, "profile steps");
    expect(result.profile.fuel_limit == 100, "profile limit");
    expect(result.profile.fuel_used == 63, "profile used");
    expect(result.profile.fuel_remaining == 37, "profile remaining");
    auto ok =
        vm::profiled_success(vm::Value::int_v(7), {"a", "b"}, "hi\n", 10, 4);
    expect(ok.ok && ok.value.int_value == 7, "profiled success value");
    expect(ok.command_stream.size() == 2, "profiled command stream");
    expect(ok.stdout_text == "hi\n", "profiled stdout text");
    expect(ok.profile.steps == 6, "profiled steps");
}

static void check_env_paths()
{
    setenv("CURLEE_BWRAP", "/tmp/custom-bwrap", 1);
    expect(vmd::find_bwrap_path() == "/tmp/custom-bwrap", "bwrap env");
    setenv("CURLEE_BWRAP", "", 1);
    expect(vmd::find_bwrap_path() == "bwrap", "bwrap empty env");
    unsetenv("CURLEE_BWRAP");
    expect(vmd::find_bwrap_path() == "bwrap", "bwrap default");
    setenv("CURLEE_PYTHON_RUNNER", "/tmp/custom-runner", 1);
    expect(vmd::find_python_runner_path() == "/tmp/custom-runner",
           "runner env");
    setenv("CURLEE_PYTHON_RUNNER", "", 1);
    const auto fallback = vmd::find_python_runner_path();
    expect(!fallback.empty(), "runner fallback non-empty");
    unsetenv("CURLEE_PYTHON_RUNNER");
    expect(!vmd::find_python_runner_path().empty(), "runner default");
}

static void check_fs_and_text()
{
    expect(vmd::response_ok_true("{\"ok\":true}"), "response ok");
    expect(!vmd::response_ok_true("{\"ok\":false}"), "response not ok");
    expect(!vmd::response_ok_true(""), "response empty");
    expect(!vmd::is_valid_fs_path(""), "path empty");
    expect(!vmd::is_valid_fs_path(std::string(513, 'a')), "path too long");
    expect(!vmd::is_valid_fs_path(std::string("a\0b", 3)), "path nul");
    expect(!vmd::is_valid_fs_path("/abs/path"), "path absolute");
    expect(!vmd::is_valid_fs_path("."), "path dot");
    expect(!vmd::is_valid_fs_path(".."), "path dotdot");
    expect(!vmd::is_valid_fs_path("a/../b"), "path inner dotdot");
    expect(!vmd::is_valid_fs_path("a/./b"), "path inner dot");
    expect(vmd::is_valid_fs_path("a/b.txt"), "path valid");
    expect(vmd::is_valid_fs_path("file.txt"), "path file valid");
    const auto missing = std::filesystem::path("/tmp/curlee-no-such-c-xyz");
    expect(!vmd::has_owner_read_permission(missing), "missing read false");
    expect(!vmd::has_owner_write_permission(missing), "missing write false");
    const auto tmp = std::filesystem::temp_directory_path() /
                     "curlee_cov_c_perm.txt";
    { std::ofstream out(tmp); out << "x"; }
    std::filesystem::permissions(tmp, std::filesystem::perms::owner_read |
                                         std::filesystem::perms::owner_write);
    expect(vmd::has_owner_read_permission(tmp), "file read");
    expect(vmd::has_owner_write_permission(tmp), "file write");
    std::filesystem::remove(tmp);
    expect(vmd::escape_tty_text("a\"b\\c") == "a\\\"b\\\\c", "escape tty");
    expect(vmd::escape_tty_text("plain") == "plain", "escape plain");
    expect(vmd::escape_tty_text("") == "", "escape empty");
    const auto& caps = vmd::empty_caps();
    expect(&caps == &vmd::empty_caps(), "empty caps stable");
}

int main()
{
    check_div_and_shift();
    check_profile();
    check_env_paths();
    check_fs_and_text();
    std::cout << "OK\n";
    return 0;
}
