// SPDX-License-Identifier: LicenseRef-Capsize-Proprietary
#include <cstdlib>
#include <curlee/cli/cli.h>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

#include "cli_harness.h"

const std::string kDefineUsage =
    "error: invalid --define (expected NAME=VALUE with NAME "
    "[A-Za-z_][A-Za-z0-9_]* and a non-negative integer VALUE): ";

// build: empty --output=.
static void check_cli_bad_args_build_empty_output()
{
    {
        std::string out;
        std::string err;
        const int rc =
            run_cli_capture({"curlee", "build", "--output="}, out, err);
        if (rc != 2)
        {
            fail("expected usage exit code for empty --output=");
        }
        expect_contains(err, "error: expected path after --output=", "stderr");
    }
}

// build: missing value after --output.
static void check_cli_bad_args_build_missing_value_after_output()
{
    {
        std::string out;
        std::string err;
        const int rc =
            run_cli_capture({"curlee", "build", "--output"}, out, err);
        if (rc != 2)
        {
            fail("expected usage exit code for missing --output arg");
        }
        expect_contains(err, "error: expected path after --output", "stderr");
    }
}

// build: empty --root=.
static void check_cli_bad_args_build_empty_root()
{
    {
        std::string out;
        std::string err;
        const int rc =
            run_cli_capture({"curlee", "build", "--root="}, out, err);
        if (rc != 2)
        {
            fail("expected usage exit code for empty --root=");
        }
        expect_contains(err, "error: expected path after --root=", "stderr");
    }
}

// build: unknown option.
static void check_cli_bad_args_build_unknown_option()
{
    {
        std::string out;
        std::string err;
        const int rc =
            run_cli_capture({"curlee", "build", "--bogus"}, out, err);
        if (rc != 2)
        {
            fail("expected usage exit code for unknown build option");
        }
        expect_contains(err, "error: unknown option: --bogus", "stderr");
    }
}

// build: missing value after -o.
static void check_cli_bad_args_build_missing_value_after_o()
{
    {
        std::string out;
        std::string err;
        const int rc = run_cli_capture({"curlee", "build", "-o"}, out, err);
        if (rc != 2)
        {
            fail("expected usage exit code for missing -o arg");
        }
        expect_contains(err, "error: expected path after -o", "stderr");
    }
}

// build: empty --target=.
static void check_cli_bad_args_build_empty_target()
{
    {
        std::string out;
        std::string err;
        const int rc =
            run_cli_capture({"curlee", "build", "--target="}, out, err);
        if (rc != 2)
        {
            fail("expected usage exit code for empty --target=");
        }
        expect_contains(err,
                        "error: expected target after --target=", "stderr");
    }
}

// build: unsupported --target value.
static void check_cli_bad_args_build_unsupported_target_value()
{
    {
        std::string out;
        std::string err;
        const int rc = run_cli_capture(
            {"curlee", "build", "--target", "bogus"}, out, err);
        if (rc != 2)
        {
            fail("expected usage exit code for unsupported --target");
        }
        expect_contains(err, "error: expected curlee build", "stderr");
    }
}

// build: valid flags but no entry file.
static void check_cli_bad_args_build_valid_flags_but_no_entry_file()
{
    {
        std::string out;
        std::string err;
        const int rc = run_cli_capture({"curlee", "build", "--target",
                                        "freestanding-c", "--output=/tmp/x.o"},
                                       out, err);
        if (rc != 2)
        {
            fail("expected usage exit code for build with no entry file");
        }
        expect_contains(err, "error: expected curlee build", "stderr");
    }
}

// build: --define with a bad name character.
static void check_cli_bad_args_build_define_with_a_bad_name_character()
{
    {
        std::string out;
        std::string err;
        const int rc = run_cli_capture(
            {"curlee", "build", "--define", "BAD-NAME=1", "x.curlee"}, out,
            err);
        if (rc != 2)
        {
            fail("expected usage exit code for bad --define name");
        }
        expect_contains(err, kDefineUsage + "BAD-NAME=1", "stderr");
    }
}

// build: --define with an all-underscore value.
static void check_cli_bad_args_build_define_with_an_all_underscore_value()
{
    {
        std::string out;
        std::string err;
        const int rc = run_cli_capture(
            {"curlee", "build", "--define", "N=_", "x.curlee"}, out, err);
        if (rc != 2)
        {
            fail(
                "expected usage exit code for underscore-only --define value");
        }
        expect_contains(err, kDefineUsage + "N=_", "stderr");
    }
}

// build: --define with an empty hex value.
static void check_cli_bad_args_build_define_with_an_empty_hex_value()
{
    {
        std::string out;
        std::string err;
        const int rc = run_cli_capture(
            {"curlee", "build", "--define", "N=0x", "x.curlee"}, out, err);
        if (rc != 2)
        {
            fail("expected usage exit code for empty hex --define value");
        }
        expect_contains(err, kDefineUsage + "N=0x", "stderr");
    }
}

// build: --define with an empty name.
static void check_cli_bad_args_build_define_with_an_empty_name()
{
    {
        std::string out;
        std::string err;
        const int rc = run_cli_capture(
            {"curlee", "build", "--define", "=5", "x.curlee"}, out, err);
        if (rc != 2)
        {
            fail("expected usage exit code for empty --define name");
        }
        expect_contains(err, kDefineUsage + "=5", "stderr");
    }
}

// build: valid defines with a missing file exercise the value paths.
static void check_cli_bad_args_build_valid_defines_with_a_missing_file()
{
    {
        std::string out;
        std::string err;
        const int rc = run_cli_capture({"curlee", "build", "--define", "N=1_0",
                                        "definitely_missing.curlee"},
                                       out, err);
        if (rc != 1)
        {
            fail("expected file-open failure for valid --define with missing "
                 "file");
        }
        expect_contains(err, "error: failed to open file", "stderr");
    }
}

// additional build define case 14
static void check_cli_bad_args_additional_build_define_case_14()
{
    {
        std::string out;
        std::string err;
        const int rc = run_cli_capture({"curlee", "build", "--define",
                                        "N=0x10", "definitely_missing.curlee"},
                                       out, err);
        if (rc != 1)
        {
            fail("expected file-open failure for hex --define with missing "
                 "file");
        }
        expect_contains(err, "error: failed to open file", "stderr");
    }
}

// build: output open failure.
static void check_cli_bad_args_build_output_open_failure()
{
    {
        std::string out;
        std::string err;
        const int rc = run_cli_capture({"curlee", "build", "-o",
                                        "/nonexistent-dir-xyz/out.c",
                                        "tests/fixtures/run_success.curlee"},
                                       out, err);
        if (rc != 1)
        {
            fail("expected error exit for build into a missing directory");
        }
        expect_contains(err,
                        "error: build failed: cannot open output file: "
                        "/nonexistent-dir-xyz/out.c",
                        "stderr");
    }
}

// build --link with an explicit stdout output is rejected.
static void check_cli_bad_args_build_link_with_an_explicit_stdout_output()
{
    {
        std::string out;
        std::string err;
        const int rc = run_cli_capture({"curlee", "build", "--link", "-o", "-",
                                        "tests/fixtures/run_success.curlee"},
                                       out, err);
        if (rc != 1)
        {
            fail("expected error exit for --link with stdout output");
        }
        expect_contains(err,
                        "error: curlee build --link requires an output file",
                        "stderr");
    }
}

// build: unsupported target with an entry file reaches the target check.
static void check_cli_bad_args_build_unsupported_target_with_an_entry_file()
{
    {
        std::string out;
        std::string err;
        const int rc = run_cli_capture({"curlee", "build", "--target", "bogus",
                                        "tests/fixtures/run_success.curlee"},
                                       out, err);
        if (rc != 2)
        {
            fail("expected usage exit code for unsupported --target with "
                 "entry");
        }
        expect_contains(err, "error: unsupported build target: bogus",
                        "stderr");
    }
}

// check: no file.
static void check_cli_bad_args_check_no_file()
{
    {
        std::string out;
        std::string err;
        const int rc = run_cli_capture({"curlee", "check"}, out, err);
        if (rc != 2)
        {
            fail("expected usage exit code for check with no file");
        }
        expect_contains(err, "error: expected <file.curlee>", "stderr");
    }
}

// check: unknown option.
static void check_cli_bad_args_check_unknown_option()
{
    {
        std::string out;
        std::string err;
        const int rc = run_cli_capture(
            {"curlee", "check", "--bogus", "x.curlee"}, out, err);
        if (rc != 2)
        {
            fail("expected usage exit code for unknown check option");
        }
        expect_contains(err, "error: unknown option: --bogus", "stderr");
    }
}

// check: second positional.
static void check_cli_bad_args_check_second_positional()
{
    {
        std::string out;
        std::string err;
        const int rc = run_cli_capture(
            {"curlee", "check", "a.curlee", "b.curlee"}, out, err);
        if (rc != 2)
        {
            fail("expected usage exit code for two check files");
        }
        expect_contains(err, "error: expected a single <file.curlee>",
                        "stderr");
    }
}

// check: bare --define.
static void check_cli_bad_args_check_bare_define()
{
    {
        std::string out;
        std::string err;
        const int rc =
            run_cli_capture({"curlee", "check", "--define"}, out, err);
        if (rc != 2)
        {
            fail("expected usage exit code for bare check --define");
        }
        expect_contains(err, "error: expected NAME=VALUE after --define",
                        "stderr");
    }
}

// check: valid --define= with a missing file exercises the value path.
static void check_cli_bad_args_check_valid_define_with_a_missing_file()
{
    {
        std::string out;
        std::string err;
        const int rc = run_cli_capture({"curlee", "check", "--define=BUF=16",
                                        "definitely_missing.curlee"},
                                       out, err);
        if (rc != 1)
        {
            fail("expected file-open failure for valid check --define= form");
        }
        expect_contains(err, "error: failed to open file", "stderr");
    }
}

// check: invalid --define= value.
static void check_cli_bad_args_check_invalid_define_value()
{
    {
        std::string out;
        std::string err;
        const int rc = run_cli_capture(
            {"curlee", "check", "--define=BAD", "x.curlee"}, out, err);
        if (rc != 2)
        {
            fail("expected usage exit code for invalid check --define= value");
        }
        expect_contains(err, kDefineUsage + "BAD", "stderr");
    }
}

// build: missing value after --opt-level (issue #291).
static void check_cli_bad_args_build_missing_value_after_opt_level()
{
    {
        std::string out;
        std::string err;
        const int rc =
            run_cli_capture({"curlee", "build", "--opt-level"}, out, err);
        if (rc != 2)
        {
            fail("expected usage exit code for missing --opt-level value");
        }
        expect_contains(err, "error: expected level after --opt-level",
                        "stderr");
    }
}

// build: empty --opt-level= (issue #291).
static void check_cli_bad_args_build_empty_opt_level()
{
    {
        std::string out;
        std::string err;
        const int rc =
            run_cli_capture({"curlee", "build", "--opt-level="}, out, err);
        if (rc != 2)
        {
            fail("expected usage exit code for empty --opt-level=");
        }
        expect_contains(err, "error: expected level after --opt-level=",
                        "stderr");
    }
}

// build: unsupported --opt-level values are rejected (issue #291).
static void check_cli_bad_args_build_unsupported_opt_level()
{
    {
        std::string out;
        std::string err;
        const int rc = run_cli_capture(
            {"curlee", "build", "--opt-level", "9", "x.curlee"}, out, err);
        if (rc != 2)
        {
            fail("expected usage exit code for bad --opt-level value");
        }
        expect_contains(err, "error: unsupported opt level: 9", "stderr");
    }
    {
        std::string out;
        std::string err;
        const int rc = run_cli_capture(
            {"curlee", "build", "--opt-level=O2", "x.curlee"}, out, err);
        if (rc != 2)
        {
            fail("expected usage exit code for bad --opt-level= value");
        }
        expect_contains(err, "error: unsupported opt level: O2", "stderr");
    }
    {
        std::string out;
        std::string err;
        const int rc =
            run_cli_capture({"curlee", "build", "-O9", "x.curlee"}, out, err);
        if (rc != 2)
        {
            fail("expected usage exit code for bad -O value");
        }
        expect_contains(err, "error: unsupported opt level: 9", "stderr");
    }
    {
        std::string out;
        std::string err;
        const int rc =
            run_cli_capture({"curlee", "build", "-O", "x.curlee"}, out, err);
        if (rc != 2)
        {
            fail("expected usage exit code for bare -O");
        }
        expect_contains(err, "error: expected level after -O", "stderr");
    }
}

// build: every documented --opt-level and the -O alias parse (issue #291).
// No entry file is given, so parsing succeeds and the missing-entry usage
// error (not an opt-level error) proves the level was accepted.
static void check_cli_bad_args_build_valid_opt_levels()
{
    const char* levels[] = {"0", "1", "2", "3", "s", "z"};
    for (const char* level : levels)
    {
        std::string out;
        std::string err;
        const int rc = run_cli_capture(
            {"curlee", "build", "--opt-level", level}, out, err);
        if (rc != 2)
        {
            fail("expected usage exit code for valid --opt-level w/o entry");
        }
        expect_contains(err, "error: expected curlee build", "stderr");
    }
    {
        std::string out;
        std::string err;
        const int rc =
            run_cli_capture({"curlee", "build", "-O2"}, out, err);
        if (rc != 2)
        {
            fail("expected usage exit code for valid -O2 w/o entry");
        }
        expect_contains(err, "error: expected curlee build", "stderr");
    }
    {
        std::string out;
        std::string err;
        const int rc = run_cli_capture(
            {"curlee", "build", "--opt-level=s"}, out, err);
        if (rc != 2)
        {
            fail("expected usage exit code for valid --opt-level= w/o entry");
        }
        expect_contains(err, "error: expected curlee build", "stderr");
    }
}
int run_cli_bad_args_added_tests()
{
    check_cli_bad_args_build_empty_output();
    check_cli_bad_args_build_missing_value_after_output();
    check_cli_bad_args_build_empty_root();
    check_cli_bad_args_build_unknown_option();
    check_cli_bad_args_build_missing_value_after_o();
    check_cli_bad_args_build_empty_target();
    check_cli_bad_args_build_unsupported_target_value();
    check_cli_bad_args_build_valid_flags_but_no_entry_file();
    check_cli_bad_args_build_define_with_a_bad_name_character();
    check_cli_bad_args_build_define_with_an_all_underscore_value();
    check_cli_bad_args_build_define_with_an_empty_hex_value();
    check_cli_bad_args_build_define_with_an_empty_name();
    check_cli_bad_args_build_valid_defines_with_a_missing_file();
    check_cli_bad_args_additional_build_define_case_14();
    check_cli_bad_args_build_output_open_failure();
    check_cli_bad_args_build_link_with_an_explicit_stdout_output();
    check_cli_bad_args_build_unsupported_target_with_an_entry_file();
    check_cli_bad_args_check_no_file();
    check_cli_bad_args_check_unknown_option();
    check_cli_bad_args_check_second_positional();
    check_cli_bad_args_check_bare_define();
    check_cli_bad_args_check_valid_define_with_a_missing_file();
    check_cli_bad_args_check_invalid_define_value();
    check_cli_bad_args_build_missing_value_after_opt_level();
    check_cli_bad_args_build_empty_opt_level();
    check_cli_bad_args_build_unsupported_opt_level();
    check_cli_bad_args_build_valid_opt_levels();
    std::cout << "OK\n";
    return 0;
}
