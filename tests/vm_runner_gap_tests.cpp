// SPDX-License-Identifier: LicenseRef-Capsize-Proprietary
//
// Gap tests for src/vm/vm_process_runner.ipp: the sub-50ms poll quantum
// arm (line 271) and the extract_error_message escape matrix. The .ipp is
// included directly, mirroring src/vm/vm.cpp, so no VM link is needed.

#include <chrono>
#include <csignal>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <iostream>
#include <optional>
#include <poll.h>
#include <string>
#include <string_view>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#include <vector>

namespace
{

#include "../src/vm/vm_process_runner.ipp"

int g_failures = 0;

void expect(bool cond, const std::string& what)
{
    if (!cond)
    {
        std::cerr << "FAIL: " << what << "\n";
        ++g_failures;
    }
}

} // namespace

int main()
{
    {
        // Timeout below the 50ms poll quantum forces the short-quantum
        // arm (line 271). /bin/true exits at once, so the call succeeds.
        const std::vector<const char*> argv = {"/bin/true", nullptr};
        const ProcResult r = run_process_argv(argv, "/bin/true", "", 49,
                                              1 * 1024 * 1024);
        expect(!r.timed_out, "short-timeout run must not time out");
        expect(r.exit_code == 0, "short-timeout run exit code");
    }

    {
        const auto got =
            extract_error_message(R"({"message":"hi"})");
        expect(got.has_value() && *got == "hi", "plain message");
    }

    {
        const auto got = extract_error_message(R"({"x":1})");
        expect(!got.has_value(), "missing needle is nullopt");
    }

    {
        // Every named escape plus an unknown one (dropped deterministically).
        const auto got = extract_error_message(
            "{\"message\":\"a\\nb\\\\c\\\"d\\re\\tf\\qg\"}");
        expect(got.has_value() && *got == "a\nb\\c\"d\re\tfg",
               "escape matrix");
    }

    {
        // A trailing backslash has no escape target: the loop ends and
        // the message is unterminated (nullopt).
        const auto got = extract_error_message("{\"message\":\"ab\\");
        expect(!got.has_value(), "trailing backslash is nullopt");
    }

    {
        const auto got = extract_error_message("{\"message\":\"abc}");
        expect(!got.has_value(), "unterminated message is nullopt");
    }

    {
        const auto got = extract_error_message("{\"message\":\"\"}");
        expect(got.has_value() && got->empty(), "empty message");
    }

    if (g_failures != 0)
    {
        return 1;
    }
    std::cout << "vm_runner_gap_tests: all passed\n";
    return 0;
}
