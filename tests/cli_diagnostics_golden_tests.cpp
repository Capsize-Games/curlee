// SPDX-License-Identifier: Apache-2.0
#include <cstdlib>
#include <curlee/cli/cli.h>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace fs = std::filesystem;

namespace
{

struct CapturedRun
{
    int rc = 0;
    std::string out;
    std::string err;
};

struct EnvVarGuard
{
    std::string key;
    bool had_old = false;
    std::string old_value;

    explicit EnvVarGuard(std::string key_in) : key(std::move(key_in))
    {
        if (const char* old = std::getenv(key.c_str()); old != nullptr)
        {
            had_old = true;
            old_value = old;
        }
    }

    ~EnvVarGuard()
    {
        if (had_old)
        {
            ::setenv(key.c_str(), old_value.c_str(), 1);
            return;
        }
        ::unsetenv(key.c_str());
    }
};

std::string slurp(const fs::path& path)
{
    std::ifstream in(path, std::ios::binary);
    if (!in)
    {
        throw std::runtime_error("failed to open file: " + path.string());
    }

    std::ostringstream buffer;
    buffer << in.rdbuf();
    return buffer.str();
}

CapturedRun run_cli(std::vector<std::string> argv_storage)
{
    std::ostringstream captured_out;
    std::ostringstream captured_err;

    std::streambuf* old_cout = std::cout.rdbuf(captured_out.rdbuf());
    std::streambuf* old_cerr = std::cerr.rdbuf(captured_err.rdbuf());

    std::vector<char*> argv;
    argv.reserve(argv_storage.size());
    for (std::string& s : argv_storage)
    {
        argv.push_back(s.data());
    }

    CapturedRun run;
    run.rc = curlee::cli::run(static_cast<int>(argv.size()), argv.data());

    std::cout.rdbuf(old_cout);
    std::cerr.rdbuf(old_cerr);
    run.out = captured_out.str();
    run.err = captured_err.str();
    return run;
}

CapturedRun run_cli_with_stdin(std::vector<std::string> argv_storage, const std::string& stdin_text)
{
    std::istringstream input(stdin_text);
    std::streambuf* old_cin = std::cin.rdbuf(input.rdbuf());
    std::cin.clear();

    const auto run = run_cli(std::move(argv_storage));

    std::cin.rdbuf(old_cin);
    return run;
}

bool check_exit_code(const std::string& case_name, int rc, bool expect_zero)
{
    if (expect_zero && rc != 0)
    {
        std::cerr << "expected zero exit code for " << case_name << "\n";
        return false;
    }
    if (!expect_zero && rc == 0)
    {
        std::cerr << "expected non-zero exit code for " << case_name << "\n";
        return false;
    }
    return true;
}

static bool run_check_requires_if_path_sensitive_case(const fs::path& golden_path)
{
    std::ostringstream captured_out;
    std::ostringstream captured_err;

    auto* old_cout = std::cout.rdbuf(captured_out.rdbuf());
    auto* old_cerr = std::cerr.rdbuf(captured_err.rdbuf());

    const std::string rel_path = "tests/fixtures/check_requires_if_path_sensitive.curlee";

    std::vector<std::string> argv_storage = {"curlee", "check", rel_path};
    std::vector<char*> argv;
    argv.reserve(argv_storage.size());
    for (auto& s : argv_storage)
    {
        argv.push_back(s.data());
    }

    const int rc = curlee::cli::run(static_cast<int>(argv.size()), argv.data());

    std::cout.rdbuf(old_cout);
    std::cerr.rdbuf(old_cerr);

    const std::string got = captured_err.str();
    const std::string expected = slurp(golden_path);

    if (rc != 0)
    {
        std::cerr << "expected zero exit code for check-requires-if-path-sensitive\n";
        return false;
    }

    if (got != expected)
    {
        std::cerr << "GOLDEN MISMATCH: " << golden_path.filename().string() << "\n";
        std::cerr << "--- expected ---\n" << expected;
        std::cerr << "--- got ---\n" << got;
        return false;
    }

    return true;
}

static bool run_check_requires_while_condition_fact_case(const fs::path& golden_path)
{
    std::ostringstream captured_out;
    std::ostringstream captured_err;

    auto* old_cout = std::cout.rdbuf(captured_out.rdbuf());
    auto* old_cerr = std::cerr.rdbuf(captured_err.rdbuf());

    const std::string rel_path = "tests/fixtures/check_requires_while_condition_fact.curlee";

    std::vector<std::string> argv_storage = {"curlee", "check", rel_path};
    std::vector<char*> argv;
    argv.reserve(argv_storage.size());
    for (auto& s : argv_storage)
    {
        argv.push_back(s.data());
    }

    const int rc = curlee::cli::run(static_cast<int>(argv.size()), argv.data());

    std::cout.rdbuf(old_cout);
    std::cerr.rdbuf(old_cerr);

    const std::string got = captured_err.str();
    const std::string expected = slurp(golden_path);

    if (rc != 0)
    {
        std::cerr << "expected zero exit code for check-requires-while-condition-fact\n";
        return false;
    }

    if (got != expected)
    {
        std::cerr << "GOLDEN MISMATCH: " << golden_path.filename().string() << "\n";
        std::cerr << "--- expected ---\n" << expected;
        std::cerr << "--- got ---\n" << got;
        return false;
    }

    return true;
}

static bool run_run_requires_divide_case(const fs::path& golden_path)
{
    std::ostringstream captured_out;
    std::ostringstream captured_err;

    auto* old_cout = std::cout.rdbuf(captured_out.rdbuf());
    auto* old_cerr = std::cerr.rdbuf(captured_err.rdbuf());

    const std::string rel_path = "tests/fixtures/check_requires_divide.curlee";

    std::vector<std::string> argv_storage = {"curlee", "run", rel_path};
    std::vector<char*> argv;
    argv.reserve(argv_storage.size());
    for (auto& s : argv_storage)
    {
        argv.push_back(s.data());
    }

    const int rc = curlee::cli::run(static_cast<int>(argv.size()), argv.data());

    std::cout.rdbuf(old_cout);
    std::cerr.rdbuf(old_cerr);

    const std::string got = captured_err.str();
    const std::string expected = slurp(golden_path);

    if (rc == 0)
    {
        std::cerr << "expected non-zero exit code for run-requires-divide\n";
        return false;
    }

    if (got != expected)
    {
        std::cerr << "GOLDEN MISMATCH: " << golden_path.filename().string() << "\n";
        std::cerr << "--- expected ---\n" << expected;
        std::cerr << "--- got ---\n" << got;
        return false;
    }

    return true;
}

static bool run_check_ensures_fail_case(const fs::path& golden_path)
{
    std::ostringstream captured_out;
    std::ostringstream captured_err;

    auto* old_cout = std::cout.rdbuf(captured_out.rdbuf());
    auto* old_cerr = std::cerr.rdbuf(captured_err.rdbuf());

    const std::string rel_path = "tests/fixtures/check_ensures_fail.curlee";

    std::vector<std::string> argv_storage = {"curlee", "check", rel_path};
    std::vector<char*> argv;
    argv.reserve(argv_storage.size());
    for (auto& s : argv_storage)
    {
        argv.push_back(s.data());
    }

    const int rc = curlee::cli::run(static_cast<int>(argv.size()), argv.data());

    std::cout.rdbuf(old_cout);
    std::cerr.rdbuf(old_cerr);

    const std::string got = captured_err.str();
    const std::string expected = slurp(golden_path);

    if (rc == 0)
    {
        std::cerr << "expected non-zero exit code for check-ensures-fail\n";
        return false;
    }

    if (got != expected)
    {
        std::cerr << "GOLDEN MISMATCH: " << golden_path.filename().string() << "\n";
        std::cerr << "--- expected ---\n" << expected;
        std::cerr << "--- got ---\n" << got;
        return false;
    }

    return true;
}

static bool run_run_ensures_fail_case(const fs::path& golden_path)
{
    std::ostringstream captured_out;
    std::ostringstream captured_err;

    auto* old_cout = std::cout.rdbuf(captured_out.rdbuf());
    auto* old_cerr = std::cerr.rdbuf(captured_err.rdbuf());

    const std::string rel_path = "tests/fixtures/check_ensures_fail.curlee";

    std::vector<std::string> argv_storage = {"curlee", "run", rel_path};
    std::vector<char*> argv;
    argv.reserve(argv_storage.size());
    for (auto& s : argv_storage)
    {
        argv.push_back(s.data());
    }

    const int rc = curlee::cli::run(static_cast<int>(argv.size()), argv.data());

    std::cout.rdbuf(old_cout);
    std::cerr.rdbuf(old_cerr);

    const std::string got = captured_err.str();
    const std::string expected = slurp(golden_path);

    if (rc == 0)
    {
        std::cerr << "expected non-zero exit code for run-ensures-fail\n";
        return false;
    }

    if (got != expected)
    {
        std::cerr << "GOLDEN MISMATCH: " << golden_path.filename().string() << "\n";
        std::cerr << "--- expected ---\n" << expected;
        std::cerr << "--- got ---\n" << got;
        return false;
    }

    return true;
}

static bool run_run_struct_not_runnable_case(const fs::path& golden_path)
{
    std::ostringstream captured_out;
    std::ostringstream captured_err;

    auto* old_cout = std::cout.rdbuf(captured_out.rdbuf());
    auto* old_cerr = std::cerr.rdbuf(captured_err.rdbuf());

    const std::string rel_path = "tests/fixtures/check_struct_ok.curlee";

    std::vector<std::string> argv_storage = {"curlee", "run", rel_path};
    std::vector<char*> argv;
    argv.reserve(argv_storage.size());
    for (auto& s : argv_storage)
    {
        argv.push_back(s.data());
    }

    const int rc = curlee::cli::run(static_cast<int>(argv.size()), argv.data());

    std::cout.rdbuf(old_cout);
    std::cerr.rdbuf(old_cerr);

    const std::string got = captured_err.str();
    const std::string expected = slurp(golden_path);

    if (rc == 0)
    {
        std::cerr << "expected non-zero exit code for run-struct-not-runnable\n";
        return false;
    }

    if (got != expected)
    {
        std::cerr << "GOLDEN MISMATCH: " << golden_path.filename().string() << "\n";
        std::cerr << "--- expected ---\n" << expected;
        std::cerr << "--- got ---\n" << got;
        return false;
    }

    return true;
}

static bool run_run_success_case(const fs::path& out_golden_path, const fs::path& err_golden_path)
{
    std::ostringstream captured_out;
    std::ostringstream captured_err;

    auto* old_cout = std::cout.rdbuf(captured_out.rdbuf());
    auto* old_cerr = std::cerr.rdbuf(captured_err.rdbuf());

    const std::string rel_path = "tests/fixtures/run_success.curlee";

    std::vector<std::string> argv_storage = {"curlee", "run", rel_path};
    std::vector<char*> argv;
    argv.reserve(argv_storage.size());
    for (auto& s : argv_storage)
    {
        argv.push_back(s.data());
    }

    const int rc = curlee::cli::run(static_cast<int>(argv.size()), argv.data());

    std::cout.rdbuf(old_cout);
    std::cerr.rdbuf(old_cerr);

    const std::string got_out = captured_out.str();
    const std::string got_err = captured_err.str();
    const std::string expected_out = slurp(out_golden_path);
    const std::string expected_err = slurp(err_golden_path);

    if (rc != 0)
    {
        std::cerr << "expected zero exit code for run-success\n";
        return false;
    }

    if (got_err != expected_err)
    {
        std::cerr << "GOLDEN MISMATCH (stderr): " << err_golden_path.filename().string() << "\n";
        std::cerr << "--- expected ---\n" << expected_err;
        std::cerr << "--- got ---\n" << got_err;
        return false;
    }

    if (got_out != expected_out)
    {
        std::cerr << "GOLDEN MISMATCH (stdout): " << out_golden_path.filename().string() << "\n";
        std::cerr << "--- expected ---\n" << expected_out;
        std::cerr << "--- got ---\n" << got_out;
        return false;
    }

    return true;
}

static bool run_run_success_with_cap_case(const fs::path& out_golden_path,
                                          const fs::path& err_golden_path)
{
    std::ostringstream captured_out;
    std::ostringstream captured_err;

    auto* old_cout = std::cout.rdbuf(captured_out.rdbuf());
    auto* old_cerr = std::cerr.rdbuf(captured_err.rdbuf());

    const std::string rel_path = "tests/fixtures/run_success.curlee";

    std::vector<std::string> argv_storage = {"curlee", "run", "--cap", "python.ffi", rel_path};
    std::vector<char*> argv;
    argv.reserve(argv_storage.size());
    for (auto& s : argv_storage)
    {
        argv.push_back(s.data());
    }

    const int rc = curlee::cli::run(static_cast<int>(argv.size()), argv.data());

    std::cout.rdbuf(old_cout);
    std::cerr.rdbuf(old_cerr);

    const std::string got_out = captured_out.str();
    const std::string got_err = captured_err.str();
    const std::string expected_out = slurp(out_golden_path);
    const std::string expected_err = slurp(err_golden_path);

    if (rc != 0)
    {
        std::cerr << "expected zero exit code for run-success-with-cap\n";
        return false;
    }

    if (got_err != expected_err)
    {
        std::cerr << "GOLDEN MISMATCH (stderr): " << err_golden_path.filename().string() << "\n";
        std::cerr << "--- expected ---\n" << expected_err;
        std::cerr << "--- got ---\n" << got_err;
        return false;
    }

    if (got_out != expected_out)
    {
        std::cerr << "GOLDEN MISMATCH (stdout): " << out_golden_path.filename().string() << "\n";
        std::cerr << "--- expected ---\n" << expected_out;
        std::cerr << "--- got ---\n" << got_out;
        return false;
    }

    return true;
}

static bool run_check_unknown_name_case(const fs::path& golden_path)
{
    std::ostringstream captured_out;
    std::ostringstream captured_err;

    auto* old_cout = std::cout.rdbuf(captured_out.rdbuf());
    auto* old_cerr = std::cerr.rdbuf(captured_err.rdbuf());

    const std::string rel_path = "tests/fixtures/check_unknown_name.curlee";

    std::vector<std::string> argv_storage = {"curlee", "check", rel_path};
    std::vector<char*> argv;
    argv.reserve(argv_storage.size());
    for (auto& s : argv_storage)
    {
        argv.push_back(s.data());
    }

    const int rc = curlee::cli::run(static_cast<int>(argv.size()), argv.data());

    std::cout.rdbuf(old_cout);
    std::cerr.rdbuf(old_cerr);

    const std::string got = captured_err.str();
    const std::string expected = slurp(golden_path);

    if (rc == 0)
    {
        std::cerr << "expected non-zero exit code for check-unknown-name\n";
        return false;
    }

    if (got != expected)
    {
        std::cerr << "GOLDEN MISMATCH: " << golden_path.filename().string() << "\n";
        std::cerr << "--- expected ---\n" << expected;
        std::cerr << "--- got ---\n" << got;
        return false;
    }

    return true;
}

static bool run_check_type_error_case(const fs::path& golden_path)
{
    std::ostringstream captured_out;
    std::ostringstream captured_err;

    auto* old_cout = std::cout.rdbuf(captured_out.rdbuf());
    auto* old_cerr = std::cerr.rdbuf(captured_err.rdbuf());

    const std::string rel_path = "tests/fixtures/check_type_error.curlee";

    std::vector<std::string> argv_storage = {"curlee", "check", rel_path};
    std::vector<char*> argv;
    argv.reserve(argv_storage.size());
    for (auto& s : argv_storage)
    {
        argv.push_back(s.data());
    }

    const int rc = curlee::cli::run(static_cast<int>(argv.size()), argv.data());

    std::cout.rdbuf(old_cout);
    std::cerr.rdbuf(old_cerr);

    const std::string got = captured_err.str();
    const std::string expected = slurp(golden_path);

    if (rc == 0)
    {
        std::cerr << "expected non-zero exit code for check-type-error\n";
        return false;
    }

    if (got != expected)
    {
        std::cerr << "GOLDEN MISMATCH: " << golden_path.filename().string() << "\n";
        std::cerr << "--- expected ---\n" << expected;
        std::cerr << "--- got ---\n" << got;
        return false;
    }

    return true;
}

static bool run_check_match_missing_arm_case(const fs::path& golden_path)
{
    std::ostringstream captured_out;
    std::ostringstream captured_err;

    auto* old_cout = std::cout.rdbuf(captured_out.rdbuf());
    auto* old_cerr = std::cerr.rdbuf(captured_err.rdbuf());

    const std::string rel_path = "tests/fixtures/check_match_missing_arm.curlee";

    std::vector<std::string> argv_storage = {"curlee", "check", rel_path};
    std::vector<char*> argv;
    argv.reserve(argv_storage.size());
    for (auto& s : argv_storage)
    {
        argv.push_back(s.data());
    }

    const int rc = curlee::cli::run(static_cast<int>(argv.size()), argv.data());

    std::cout.rdbuf(old_cout);
    std::cerr.rdbuf(old_cerr);

    const std::string got = captured_err.str();
    const std::string expected = slurp(golden_path);

    if (rc == 0)
    {
        std::cerr << "expected non-zero exit code for check-match-missing-arm\n";
        return false;
    }

    if (got != expected)
    {
        std::cerr << "GOLDEN MISMATCH: " << golden_path.filename().string() << "\n";
        std::cerr << "--- expected ---\n" << expected;
        std::cerr << "--- got ---\n" << got;
        return false;
    }

    return true;
}

static bool run_check_if_condition_type_error_case(const fs::path& golden_path)
{
    std::ostringstream captured_out;
    std::ostringstream captured_err;

    auto* old_cout = std::cout.rdbuf(captured_out.rdbuf());
    auto* old_cerr = std::cerr.rdbuf(captured_err.rdbuf());

    const std::string rel_path = "tests/fixtures/check_if_condition_type_error.curlee";

    std::vector<std::string> argv_storage = {"curlee", "check", rel_path};
    std::vector<char*> argv;
    argv.reserve(argv_storage.size());
    for (auto& s : argv_storage)
    {
        argv.push_back(s.data());
    }

    const int rc = curlee::cli::run(static_cast<int>(argv.size()), argv.data());

    std::cout.rdbuf(old_cout);
    std::cerr.rdbuf(old_cerr);

    const std::string got = captured_err.str();
    const std::string expected = slurp(golden_path);

    if (rc == 0)
    {
        std::cerr << "expected non-zero exit code for if-condition-type-error\n";
        return false;
    }

    if (got != expected)
    {
        std::cerr << "GOLDEN MISMATCH: " << golden_path.filename().string() << "\n";
        std::cerr << "--- expected ---\n" << expected;
        std::cerr << "--- got ---\n" << got;
        return false;
    }

    return true;
}

static bool run_check_struct_ok_case(const fs::path& golden_path)
{
    std::ostringstream captured_out;
    std::ostringstream captured_err;

    auto* old_cout = std::cout.rdbuf(captured_out.rdbuf());
    auto* old_cerr = std::cerr.rdbuf(captured_err.rdbuf());

    const std::string rel_path = "tests/fixtures/check_struct_ok.curlee";

    std::vector<std::string> argv_storage = {"curlee", "check", rel_path};
    std::vector<char*> argv;
    argv.reserve(argv_storage.size());
    for (auto& s : argv_storage)
    {
        argv.push_back(s.data());
    }

    const int rc = curlee::cli::run(static_cast<int>(argv.size()), argv.data());

    std::cout.rdbuf(old_cout);
    std::cerr.rdbuf(old_cerr);

    const std::string got = captured_err.str();
    const std::string expected = slurp(golden_path);

    if (rc != 0)
    {
        std::cerr << "expected zero exit code for check-struct-ok\n";
        return false;
    }

    if (got != expected)
    {
        std::cerr << "GOLDEN MISMATCH: " << golden_path.filename().string() << "\n";
        std::cerr << "--- expected ---\n" << expected;
        std::cerr << "--- got ---\n" << got;
        return false;
    }

    return true;
}

bool check_text_equal(const std::string& label, const fs::path& golden_path, const std::string& got,
                      const std::string& expected);

static bool run_run_python_ffi_case(std::vector<std::string> argv_storage,
                                    const fs::path& out_golden_path,
                                    const fs::path& err_golden_path, const std::string& case_name,
                                    int expected_exit_code)
{
    std::ostringstream captured_out;
    std::ostringstream captured_err;

    auto* old_cout = std::cout.rdbuf(captured_out.rdbuf());
    auto* old_cerr = std::cerr.rdbuf(captured_err.rdbuf());

    std::vector<char*> argv;
    argv.reserve(argv_storage.size());
    for (auto& s : argv_storage)
    {
        argv.push_back(s.data());
    }

    const int rc = curlee::cli::run(static_cast<int>(argv.size()), argv.data());

    std::cout.rdbuf(old_cout);
    std::cerr.rdbuf(old_cerr);

    const std::string got_out = captured_out.str();
    const std::string got_err = captured_err.str();
    const std::string expected_out = slurp(out_golden_path);
    const std::string expected_err = slurp(err_golden_path);

    if (rc != expected_exit_code)
    {
        std::cerr << "expected exit code " << expected_exit_code << " for " << case_name << ", got "
                  << rc << "\n";
        return false;
    }

    if (!check_text_equal("stderr", err_golden_path, got_err, expected_err))
    {
        return false;
    }
    return check_text_equal("stdout", out_golden_path, got_out, expected_out);
}

bool check_text_equal(const std::string& label, const fs::path& golden_path, const std::string& got,
                      const std::string& expected)
{
    if (got == expected)
    {
        return true;
    }

    std::cerr << "GOLDEN MISMATCH (" << label << "): " << golden_path.filename().string() << "\n";
    std::cerr << "--- expected ---\n" << expected;
    std::cerr << "--- got ---\n" << got;
    return false;
}

bool run_stderr_case(const std::string& case_name, std::vector<std::string> argv_storage,
                     const fs::path& err_golden_path, bool expect_zero)
{
    const CapturedRun run = run_cli(std::move(argv_storage));
    if (!check_exit_code(case_name, run.rc, expect_zero))
    {
        return false;
    }

    const std::string expected_err = slurp(err_golden_path);
    return check_text_equal("stderr", err_golden_path, run.err, expected_err);
}

bool run_stdio_case(const std::string& case_name, std::vector<std::string> argv_storage,
                    const fs::path& out_golden_path, const fs::path& err_golden_path,
                    bool expect_zero)
{
    const CapturedRun run = run_cli(std::move(argv_storage));
    if (!check_exit_code(case_name, run.rc, expect_zero))
    {
        return false;
    }

    const std::string expected_out = slurp(out_golden_path);
    const std::string expected_err = slurp(err_golden_path);

    if (!check_text_equal("stderr", err_golden_path, run.err, expected_err))
    {
        return false;
    }
    return check_text_equal("stdout", out_golden_path, run.out, expected_out);
}

bool run_stdio_case_with_stdin(const std::string& case_name, std::vector<std::string> argv_storage,
                               std::string stdin_text, const fs::path& out_golden_path,
                               const fs::path& err_golden_path, bool expect_zero)
{
    const CapturedRun run = run_cli_with_stdin(std::move(argv_storage), stdin_text);
    if (!check_exit_code(case_name, run.rc, expect_zero))
    {
        return false;
    }

    const std::string expected_out = slurp(out_golden_path);
    const std::string expected_err = slurp(err_golden_path);

    if (!check_text_equal("stderr", err_golden_path, run.err, expected_err))
    {
        return false;
    }
    return check_text_equal("stdout", out_golden_path, run.out, expected_out);
}

bool run_stderr_case_with_stdin(const std::string& case_name, std::vector<std::string> argv_storage,
                                std::string stdin_text, const fs::path& err_golden_path,
                                bool expect_zero)
{
    const CapturedRun run = run_cli_with_stdin(std::move(argv_storage), stdin_text);
    if (!check_exit_code(case_name, run.rc, expect_zero))
    {
        return false;
    }

    const std::string expected_err = slurp(err_golden_path);
    return check_text_equal("stderr", err_golden_path, run.err, expected_err);
}

} // namespace

int main(int argc, char** argv)
{
    if (argc != 2)
    {
        std::cerr << "usage: curlee_cli_diagnostics_golden_tests <tests/cli_diagnostics-dir>\n";
        return 2;
    }

    const fs::path dir = fs::path(argv[1]);
    const fs::path stdlib_v1_root = fs::path("stdlib") / "v1";

    const fs::path rel_missing_file = fs::path("tests/fixtures/does_not_exist.cur");
    const fs::path rel_requires_divide = fs::path("tests/fixtures/check_requires_divide.curlee");
    const fs::path rel_refinement_implies =
        fs::path("tests/fixtures/check_refinement_implies.curlee");
    const fs::path rel_if_path_sensitive =
        fs::path("tests/fixtures/check_requires_if_path_sensitive.curlee");
    const fs::path rel_while_condition_fact =
        fs::path("tests/fixtures/check_requires_while_condition_fact.curlee");
    const fs::path rel_unknown_name = fs::path("tests/fixtures/check_unknown_name.curlee");
    const fs::path rel_type_error = fs::path("tests/fixtures/check_type_error.curlee");
    const fs::path rel_struct_ok = fs::path("tests/fixtures/check_struct_ok.curlee");
    const fs::path rel_ensures_fail = fs::path("tests/fixtures/check_ensures_fail.curlee");
    const fs::path rel_extern_assumed = fs::path("tests/fixtures/check_extern_assumed.curlee");
    const fs::path rel_phys_framebuffer = fs::path("tests/fixtures/check_phys_framebuffer.curlee");
    const fs::path rel_phys_read_contract =
        fs::path("tests/fixtures/check_phys_read_contract.curlee");
    const fs::path rel_phys_read_requires =
        fs::path("tests/fixtures/check_phys_read_requires.curlee");
    const fs::path rel_phys_mem_ok = fs::path("tests/fixtures/check_phys_mem_ok.curlee");
    const fs::path rel_phys_non_literal_addr =
        fs::path("tests/fixtures/check_phys_non_literal_addr.curlee");
    const fs::path rel_phys_outside_unsafe =
        fs::path("tests/fixtures/check_phys_outside_unsafe.curlee");
    const fs::path rel_phys_missing_cap = fs::path("tests/fixtures/check_phys_missing_cap.curlee");
    const fs::path rel_phys_arithmetic = fs::path("tests/fixtures/check_phys_arithmetic.curlee");
    const fs::path rel_phys_string_element =
        fs::path("tests/fixtures/check_phys_string_element.curlee");
    const fs::path rel_phys_read_non_phys =
        fs::path("tests/fixtures/check_phys_read_non_phys.curlee");
    const fs::path rel_io_port_ok = fs::path("tests/fixtures/check_io_port_ok.curlee");
    // Large Int literals in [2^63, 2^64-1] (issue #276 review finding: the
    // verifier's IntExpr lowering must not corrupt them to negative).
    const fs::path rel_int_literal_64bit =
        fs::path("tests/fixtures/check_int_literal_64bit.curlee");
    const fs::path rel_int_literal_64bit_fail =
        fs::path("tests/fixtures/check_int_literal_64bit_fail.curlee");
    // Int literals at or above 2^64 (issue #276 review round 2: hex and
    // underscore lexemes must not abort the process via an uncaught
    // z3::exception from the raw lexeme; they must lower to their exact value
    // like the plain decimal form).
    const fs::path rel_int_literal_2_64 =
        fs::path("tests/fixtures/check_int_literal_2_64.curlee");
    const fs::path rel_int_literal_2_64_fail =
        fs::path("tests/fixtures/check_int_literal_2_64_fail.curlee");
    const fs::path rel_io_port_outside_unsafe =
        fs::path("tests/fixtures/check_io_port_outside_unsafe.curlee");
    const fs::path rel_io_port_missing_cap =
        fs::path("tests/fixtures/check_io_port_missing_cap.curlee");
    const fs::path rel_io_port_runtime_port =
        fs::path("tests/fixtures/check_io_port_runtime_port.curlee");
    const fs::path rel_io_port_non_int_port =
        fs::path("tests/fixtures/check_io_port_non_int_port.curlee");
    const fs::path rel_io_port_read_contract =
        fs::path("tests/fixtures/check_io_port_read_contract.curlee");
    const fs::path rel_io_port_read_contract_runtime =
        fs::path("tests/fixtures/check_io_port_read_contract_runtime.curlee");
    const fs::path rel_io_port_value_type =
        fs::path("tests/fixtures/check_io_port_value_type.curlee");
    // Runtime-address physical memory reads (issue #279): the mb2.c multiboot2
    // tag walk — a general Int/U64 address (runtime base + mutable cursor) reads
    // opaque values that can be compared/bit-tested but never contracted on; a
    // non-integer address is rejected by the type checker.
    const fs::path rel_phys_read_runtime =
        fs::path("tests/fixtures/check_phys_read_runtime.curlee");
    const fs::path rel_phys_read_runtime_addr =
        fs::path("tests/fixtures/check_phys_read_runtime_addr.curlee");
    const fs::path rel_phys_read_runtime_contract =
        fs::path("tests/fixtures/check_phys_read_runtime_contract.curlee");
    // Runtime-address physical memory writes (issue #285): the fb.c pixel-write
    // pattern — a general Int/U64 address (runtime framebuffer base + mutable
    // pixel cursor) with the color value adapting from an Int literal; a
    // non-integer address and a mismatched value width are rejected by the type
    // checker.
    const fs::path rel_phys_write_runtime =
        fs::path("tests/fixtures/check_phys_write_runtime.curlee");
    const fs::path rel_phys_write_runtime_addr =
        fs::path("tests/fixtures/check_phys_write_runtime_addr.curlee");
    const fs::path rel_phys_write_runtime_value =
        fs::path("tests/fixtures/check_phys_write_runtime_value.curlee");
    // Address-of a Curlee-owned fixed-size array (issue #286): the DMA
    // descriptor-filling primitive — an Int address for a local/static array
    // binding that flows into the runtime phys builtins (issues #279/#285)
    // and a descriptor's U64 field (Int -> U64 widening, issue #277). Scalar
    // and indexed-element targets and uses outside `unsafe` are rejected by
    // the type checker; the value is trusted/opaque to the verifier (stable
    // per array binding, never assumed numerically).
    const fs::path rel_addr_of = fs::path("tests/fixtures/check_addr_of.curlee");
    const fs::path rel_addr_of_scalar =
        fs::path("tests/fixtures/check_addr_of_scalar.curlee");
    const fs::path rel_addr_of_outside_unsafe =
        fs::path("tests/fixtures/check_addr_of_outside_unsafe.curlee");
    const fs::path rel_addr_of_element =
        fs::path("tests/fixtures/check_addr_of_element.curlee");
    const fs::path rel_addr_of_opaque =
        fs::path("tests/fixtures/check_addr_of_opaque.curlee");
    const fs::path rel_addr_of_shadow_static =
        fs::path("tests/fixtures/check_addr_of_shadow_static.curlee");
    const fs::path rel_addr_of_shadow_local =
        fs::path("tests/fixtures/check_addr_of_shadow_local.curlee");
    const fs::path rel_addr_of_shadow_scoped =
        fs::path("tests/fixtures/check_addr_of_shadow_scoped.curlee");
    const fs::path rel_addr_of_shadow_honest =
        fs::path("tests/fixtures/check_addr_of_shadow_honest.curlee");
    // Checked pointers (issue #340, first fragment): in-bounds offset
    // formation/reads verify; out-of-bounds, cross-object and
    // scope-escape uses fail with span-precise diagnostics.
    const fs::path rel_ptr_oob_read =
        fs::path("tests/fixtures/check_ptr_oob_read.curlee");
    const fs::path rel_ptr_cross_object =
        fs::path("tests/fixtures/check_ptr_cross_object.curlee");
    const fs::path rel_ptr_scope_escape =
        fs::path("tests/fixtures/check_ptr_scope_escape.curlee");
    const fs::path rel_unsigned_inspect =
        fs::path("tests/fixtures/check_unsigned_inspect.curlee");
    // U64 construction from Int/literal (issue #277).
    const fs::path rel_u64_widen = fs::path("tests/fixtures/check_u64_widen.curlee");
    const fs::path rel_u64_widen_oob =
        fs::path("tests/fixtures/check_u64_widen_oob.curlee");
    const fs::path rel_run_missing_stdout_cap = fs::path("tests/fixtures/r.curlee");
    const fs::path rel_run_missing_tty_cap = fs::path("tests/fixtures/run_missing_tty_cap.curlee");
    const fs::path rel_run_read_line = fs::path("tests/fixtures/run_read_line.curlee");
    const fs::path rel_run_tty_order = fs::path("tests/fixtures/run_tty_order.curlee");
    const fs::path rel_run_success = fs::path("tests/fixtures/run_success.curlee");
    const fs::path rel_run_read_line_over_limit =
        fs::path("tests/fixtures/run_read_line_over_limit.curlee");
    const fs::path rel_fuel_straightline_low =
        fs::path("tests/fixtures/check_fuel_straightline_low.curlee");
    const fs::path rel_fuel_straightline_ok =
        fs::path("tests/fixtures/check_fuel_straightline_ok.curlee");
    const fs::path rel_fuel_loop_no_decreases =
        fs::path("tests/fixtures/check_fuel_loop_no_decreases.curlee");
    const fs::path rel_fuel_callgraph_ok =
        fs::path("tests/fixtures/check_fuel_callgraph_ok.curlee");
    const fs::path rel_fuel_callgraph_low =
        fs::path("tests/fixtures/check_fuel_callgraph_low.curlee");
    const fs::path rel_fuel_extern_ok = fs::path("tests/fixtures/check_fuel_extern_ok.curlee");
    const fs::path rel_fuel_extern_missing =
        fs::path("tests/fixtures/check_fuel_extern_missing.curlee");
    const fs::path rel_fuel_loop_shadowed_variant =
        fs::path("tests/fixtures/check_fuel_loop_shadowed_variant.curlee");
    const fs::path rel_fuel_nested_call_low =
        fs::path("tests/fixtures/check_fuel_nested_call_low.curlee");
    const fs::path rel_fuel_recursive =
        fs::path("tests/fixtures/check_fuel_recursive.curlee");
    // Runtime-address physical writes (issue #285, review round 1): the fuel
    // cost model must charge the volatile store (addr + value + 1), so a
    // `[ fuel 1; ]` bound on one write must FAIL, and a sufficient bound (4)
    // must pass.
    const fs::path rel_fuel_phys_write_low =
        fs::path("tests/fixtures/check_fuel_phys_write_low.curlee");
    const fs::path rel_fuel_phys_write_ok =
        fs::path("tests/fixtures/check_fuel_phys_write_ok.curlee");
    // Assignment statements (issue #268) diagnostics.
    const fs::path rel_assign_bounded_sum =
        fs::path("tests/fixtures/check_assign_bounded_sum.curlee");
    const fs::path rel_assign_type_mismatch =
        fs::path("tests/fixtures/check_assign_type_mismatch.curlee");
    const fs::path rel_assign_unknown = fs::path("tests/fixtures/check_assign_unknown.curlee");
    const fs::path rel_assign_param = fs::path("tests/fixtures/check_assign_param.curlee");
    const fs::path rel_assign_shadowed_invariant =
        fs::path("tests/fixtures/check_assign_shadowed_invariant.curlee");
    const fs::path rel_assign_loop_poststate =
        fs::path("tests/fixtures/check_assign_loop_poststate.curlee");
    const fs::path rel_run_assign = fs::path("tests/fixtures/run_assign.curlee");
    // Error handling and collections (issue #390).
    const fs::path rel_issue390_ok =
        fs::path("tests/fixtures/check_issue390_ok.curlee");
    const fs::path rel_issue390_fuel_ok =
        fs::path("tests/fixtures/check_issue390_fuel_ok.curlee");
    const fs::path rel_issue390_try_position =
        fs::path("tests/fixtures/check_issue390_try_position.curlee");
    const fs::path rel_issue390_option_contract =
        fs::path("tests/fixtures/check_issue390_option_contract.curlee");
    const fs::path rel_issue390_ghost_try =
        fs::path("tests/fixtures/check_issue390_ghost_try.curlee");
    const fs::path rel_issue390_fuel_low =
        fs::path("tests/fixtures/check_issue390_fuel_low.curlee");
    const fs::path rel_issue390_fuel_unknown =
        fs::path("tests/fixtures/check_issue390_fuel_unknown.curlee");
    const fs::path rel_issue390_run_ok =
        fs::path("tests/fixtures/run_issue390_ok.curlee");
    const fs::path rel_issue390_unwrap_none =
        fs::path("tests/fixtures/run_issue390_unwrap_none.curlee");
    const fs::path rel_issue390_map_missing =
        fs::path("tests/fixtures/run_issue390_map_missing.curlee");
    // Fixed-size arrays (issue #278) diagnostics.
    const fs::path rel_array_ring = fs::path("tests/fixtures/check_array_ring.curlee");
    const fs::path rel_equiv_ok =
        fs::path("tests/fixtures/check_equiv_straightline_ok.curlee");
    const fs::path rel_equiv_off_by_one =
        fs::path("tests/fixtures/check_equiv_off_by_one.curlee");
    const fs::path rel_equiv_ghost_ok =
        fs::path("tests/fixtures/check_equiv_ensures_ghost_fn_ok.curlee");
    const fs::path rel_equiv_ghost_fail =
        fs::path("tests/fixtures/check_equiv_ensures_ghost_fn_fail.curlee");
    const fs::path rel_equiv_transfer_ok =
        fs::path("tests/fixtures/check_equiv_stateful_transfer_ok.curlee");
    const fs::path rel_equiv_loop =
        fs::path("tests/fixtures/check_equiv_loop_unsupported.curlee");
    const fs::path rel_array_oob_const =
        fs::path("tests/fixtures/check_array_oob_const.curlee");
    const fs::path rel_array_oob_neg = fs::path("tests/fixtures/check_array_oob_neg.curlee");
    const fs::path rel_array_oob_unproven =
        fs::path("tests/fixtures/check_array_oob_unproven.curlee");
    const fs::path rel_array_oob_return_unproven =
        fs::path("tests/fixtures/check_array_oob_return_unproven.curlee");
    const fs::path rel_array_len_mismatch =
        fs::path("tests/fixtures/check_array_len_mismatch.curlee");
    const fs::path rel_array_elem_mismatch =
        fs::path("tests/fixtures/check_array_elem_mismatch.curlee");
    const fs::path rel_array_reject_multi =
        fs::path("tests/fixtures/check_array_reject_multi.curlee");
    const fs::path rel_array_reject_bare =
        fs::path("tests/fixtures/check_array_reject_bare.curlee");
    const fs::path rel_array_reject_field =
        fs::path("tests/fixtures/check_array_reject_field.curlee");
    const fs::path rel_array_reject_param =
        fs::path("tests/fixtures/check_array_reject_param.curlee");
    const fs::path rel_array_reject_return =
        fs::path("tests/fixtures/check_array_reject_return.curlee");
    const fs::path rel_array_reject_ghost =
        fs::path("tests/fixtures/check_array_reject_ghost.curlee");
    const fs::path rel_array_reject_unsupported_elem =
        fs::path("tests/fixtures/check_array_reject_unsupported_elem.curlee");
    // Fixed-size arrays run in the VM (issue #300): the local and static array
    // fixtures below are positive `curlee run` cases.
    const fs::path rel_run_array_vm = fs::path("tests/fixtures/run_array_vm.curlee");
    // Memory-budget fixture (issue #379): the same 8-element array shape
    // fails with `out of memory` under `--max-memory 16` (see below).
    const fs::path rel_run_memory_budget =
        fs::path("tests/fixtures/run_memory_budget.curlee");
    // Module-level mutable state (issue #287) diagnostics.
    const fs::path rel_static_state = fs::path("tests/fixtures/check_static_state.curlee");
    const fs::path rel_static_contract_global =
        fs::path("tests/fixtures/check_static_contract_global.curlee");
    const fs::path rel_static_requires_global =
        fs::path("tests/fixtures/check_static_requires_global.curlee");
    const fs::path rel_static_invariant_global =
        fs::path("tests/fixtures/check_static_invariant_global.curlee");
    const fs::path rel_static_type_mismatch =
        fs::path("tests/fixtures/check_static_type_mismatch.curlee");
    const fs::path rel_static_non_literal =
        fs::path("tests/fixtures/check_static_non_literal.curlee");
    const fs::path rel_static_duplicate =
        fs::path("tests/fixtures/check_static_duplicate.curlee");
    const fs::path rel_static_fn_conflict =
        fs::path("tests/fixtures/check_static_fn_conflict.curlee");
    const fs::path rel_static_unsupported_type =
        fs::path("tests/fixtures/check_static_unsupported_type.curlee");
    const fs::path rel_static_array_len_mismatch =
        fs::path("tests/fixtures/check_static_array_len_mismatch.curlee");
    const fs::path rel_static_array_not_repeat =
        fs::path("tests/fixtures/check_static_array_not_repeat.curlee");
    const fs::path rel_static_u8_scalar =
        fs::path("tests/fixtures/check_static_u8_scalar.curlee");
    const fs::path rel_static_oob = fs::path("tests/fixtures/check_static_oob.curlee");
    // Constant-array ingestion fixtures (issue #306 track 1 / #311, phase I-A)
    // live next to their `.npy` blobs, because an ingest path resolves relative
    // to the declaring source file's directory (import root #1) and `..` is
    // rejected by design.
    const fs::path ingest_dir = fs::path("tests/fixtures/ingest");
    // Floating-point support (issue #305): the F1 front end type-checks F32/F64
    // and rejects every out-of-scope float construct with a span-precise hard
    // error; the F2 codegen/VM work makes float programs RUN and EMIT (x86_64),
    // while the i386 freestanding target rejects F32/F64 (§5.5).
    const fs::path rel_float_ok = fs::path("tests/fixtures/check_float_ok.curlee");
    const fs::path rel_run_float_value = fs::path("tests/fixtures/run_float_value.curlee");
    const fs::path rel_run_float_array_value =
        fs::path("tests/fixtures/run_float_array_value.curlee");
    const fs::path rel_float_reject_ops =
        fs::path("tests/fixtures/check_float_reject_ops.curlee");
    const fs::path rel_float_reject_contract =
        fs::path("tests/fixtures/check_float_reject_contract.curlee");
    const fs::path rel_float_reject_function_contract =
        fs::path("tests/fixtures/check_float_reject_function_contract.curlee");
    const fs::path rel_float_reject_bool_position =
        fs::path("tests/fixtures/check_float_reject_bool_position.curlee");
    const fs::path rel_float_reject_refinement =
        fs::path("tests/fixtures/check_float_reject_refinement.curlee");
    const fs::path rel_float_reject_ghost =
        fs::path("tests/fixtures/check_float_reject_ghost.curlee");
    const fs::path rel_build_float_local = fs::path("tests/fixtures/build_float_local.curlee");
    // Regression (issue #305 review): a float-bearing signature must not skip the
    // function body. Body-level obligations that do not depend on a float value
    // (array bounds, integer call-site requires) are still checked.
    const fs::path rel_float_body_bounds =
        fs::path("tests/fixtures/check_float_body_bounds.curlee");
    const fs::path rel_float_body_call_requires =
        fs::path("tests/fixtures/check_float_body_call_requires.curlee");
    const fs::path rel_float_main_bounds =
        fs::path("tests/fixtures/check_float_main_bounds.curlee");
    const fs::path rel_float_implicit_conversion =
        fs::path("tests/fixtures/check_float_implicit_conversion.curlee");
    const fs::path rel_float_predicate =
        fs::path("tests/fixtures/check_float_predicate.curlee");
    // Regression (issue #305 F1 review, blocker 1): a float-typed `let`
    // initializer or assignment RHS must still be walked for obligations
    // (array bounds), and (blocker 2) a float-signature or non-Int/Bool
    // parameter callee must still lower its arguments. Every fixture below was
    // silently accepted (rc 0, no output) before the fix.
    const fs::path rel_float_let_index_bounds =
        fs::path("tests/fixtures/check_float_let_index_bounds.curlee");
    const fs::path rel_float_let_index_bounds_float_fn =
        fs::path("tests/fixtures/check_float_let_index_bounds_float_fn.curlee");
    const fs::path rel_float_assign_index_bounds =
        fs::path("tests/fixtures/check_float_assign_index_bounds.curlee");
    const fs::path rel_float_callee_arg_bounds =
        fs::path("tests/fixtures/check_float_callee_arg_bounds.curlee");
    const fs::path rel_float_callee_arg_assign_bounds =
        fs::path("tests/fixtures/check_float_callee_arg_assign_bounds.curlee");
    const fs::path rel_float_callee_int_let_arg_bounds =
        fs::path("tests/fixtures/check_float_callee_int_let_arg_bounds.curlee");
    const fs::path rel_unsigned_callee_arg_bounds =
        fs::path("tests/fixtures/check_unsigned_callee_arg_bounds.curlee");
    // Regression (issue #305 F1 follow-up FU-1): expressions inside an `unsafe`
    // block must be given expression ids so TypeInfo resolves their types. A
    // float binding plus Phys read/write inside `unsafe` (the F1 target shape)
    // used to be rejected with spurious float/call diagnostics.
    const fs::path rel_float_unsafe_phys =
        fs::path("tests/fixtures/check_float_unsafe_phys.curlee");
    // Regression (issue #305 F1 follow-up FU-2): the "cannot model the result"
    // guard must not key on the syntactic root. A direct, clause-free
    // float-signature call initializer leaves the binding soundly unconstrained
    // (accepted); a compound initializer/RHS or a callee that mixes a modelled
    // (Int/Bool) parameter with its float one IS needed and fails closed.
    const fs::path rel_float_signature_call_direct =
        fs::path("tests/fixtures/check_float_signature_call_direct.curlee");
    const fs::path rel_float_signature_call_compound =
        fs::path("tests/fixtures/check_float_signature_call_compound.curlee");
    const fs::path rel_float_signature_call_mixed =
        fs::path("tests/fixtures/check_float_signature_call_mixed.curlee");
    const fs::path rel_float_signature_call_assign =
        fs::path("tests/fixtures/check_float_signature_call_assign.curlee");
    const fs::path rel_float_signature_call_assign_direct =
        fs::path("tests/fixtures/check_float_signature_call_assign_direct.curlee");
    // Issue #305 phase F3: the float-contract fixtures.
    const fs::path rel_float_contract_linear =
        fs::path("tests/fixtures/check_float_contract_linear.curlee");
    const fs::path rel_float_reject_nonlinear_product =
        fs::path("tests/fixtures/check_float_reject_nonlinear_product.curlee");
    const fs::path rel_float_reject_computed_equality =
        fs::path("tests/fixtures/check_float_reject_computed_equality.curlee");
    const fs::path rel_float_computed_inequality =
        fs::path("tests/fixtures/check_float_computed_inequality.curlee");
    const fs::path rel_float_div_no_floor =
        fs::path("tests/fixtures/check_float_div_no_floor.curlee");
    const fs::path rel_float_cond_branch_fact =
        fs::path("tests/fixtures/check_float_cond_branch_fact.curlee");
    // Issue #305 phase F3 soundness fix: strict float comparisons need a strict
    // `prove` margin and a non-strict `deny` margin. The first two fixtures pin
    // the two executed false proofs (a strict `>`/`<` clause discharged for
    // equal operands, and the else branch of `if (a > b)` proving anything for
    // a == b); the third pins the same deny fact on the `while` exit path. The
    // two positive controls pin that a genuinely provable strict clause and the
    // unchanged non-strict `>=`/`<=` fragment still verify.
    const fs::path rel_float_strict_prove_gt =
        fs::path("tests/fixtures/check_float_strict_prove_gt.curlee");
    const fs::path rel_float_strict_prove_lt =
        fs::path("tests/fixtures/check_float_strict_prove_lt.curlee");
    const fs::path rel_float_else_leak = fs::path("tests/fixtures/check_float_else_leak.curlee");
    const fs::path rel_float_while_deny = fs::path("tests/fixtures/check_float_while_deny.curlee");
    const fs::path rel_float_strict_margin_ok =
        fs::path("tests/fixtures/check_float_strict_margin_ok.curlee");
    const fs::path rel_float_nonstrict_margin_ok =
        fs::path("tests/fixtures/check_float_nonstrict_margin_ok.curlee");
    // Issue #305 phase F3 fix: the §4.3 step-3 divisor floor buffered while
    // lowering an expression in an Int-returning function used to be dropped
    // (rc 0); every function exit path must now discharge it.
    const fs::path rel_float_div_floor_buffered =
        fs::path("tests/fixtures/check_float_div_floor_buffered.curlee");
    // Issue #305 phase F3 soundness fix (negation role): `prove(!A)` must be
    // `!assume(A)` (the contrapositive of `A => assume(A)`), NOT `deny(A)`,
    // which is only necessary for `!A`. The three must-fail fixtures below were
    // all silently accepted (rc 0) before the fix; the positive control pins
    // that the provable negated and non-negated fragments are unweakened.
    const fs::path rel_float_neg_clause_repro =
        fs::path("tests/fixtures/check_float_neg_clause_repro.curlee");
    const fs::path rel_float_neg_clause_boundary_mid1 =
        fs::path("tests/fixtures/check_float_neg_clause_boundary_mid1.curlee");
    const fs::path rel_float_neg_clause_boundary_mid100 =
        fs::path("tests/fixtures/check_float_neg_clause_boundary_mid100.curlee");
    const fs::path rel_float_neg_clause_ok =
        fs::path("tests/fixtures/check_float_neg_clause_ok.curlee");
    // Issue #305 phase F3 loop-carried soundness blocker: a float binding the
    // loop body assigns must not leak its pre-loop `let` fact into the
    // continuation. The must-fail fixture covers `<`/`>` in F64 and F32; the
    // positive control pins that legitimate float loops (an invariant loop, a
    // loop whose post-loop value is not loop-carried, and a float branch join)
    // still verify.
    const fs::path rel_float_loop_poststate =
        fs::path("tests/fixtures/check_float_loop_poststate.curlee");
    const fs::path rel_float_loop_ok =
        fs::path("tests/fixtures/check_float_loop_ok.curlee");
    const fs::path rel_run_global_state = fs::path("tests/fixtures/run_global_state.curlee");
    const fs::path rel_run_static_array_vm =
        fs::path("tests/fixtures/run_static_array_vm.curlee");
    // External-linkage module state (issue #297) diagnostics: the extern
    // static form passes `check` exactly like a `static` (same validation),
    // and `run` rejects it as freestanding-only (the VM has no external
    // code/linker to honor the linkage contract).
    const fs::path rel_extern_static_ok =
        fs::path("tests/fixtures/check_extern_static_ok.curlee");
    const fs::path rel_extern_static_non_literal =
        fs::path("tests/fixtures/check_extern_static_non_literal.curlee");
    const fs::path rel_run_extern_static_vm_reject =
        fs::path("tests/fixtures/run_extern_static_vm_reject.curlee");

    const fs::path check_requires_divide_golden = dir / "check_requires_divide.golden";
    const fs::path check_refinement_implies_golden = dir / "check_refinement_implies.golden";
    const fs::path check_requires_if_path_sensitive_golden =
        dir / "check_requires_if_path_sensitive.golden";
    const fs::path check_requires_while_condition_fact_golden =
        dir / "check_requires_while_condition_fact.golden";
    const fs::path check_unknown_name_golden = dir / "check_unknown_name.golden";
    const fs::path check_type_error_golden = dir / "check_type_error.golden";
    const fs::path check_match_missing_arm_golden = dir / "check_match_missing_arm.golden";
    const fs::path check_if_condition_type_error_golden =
        dir / "check_if_condition_type_error.golden";
    const fs::path run_requires_divide_golden = dir / "run_requires_divide.golden";
    const fs::path check_ensures_fail_golden = dir / "check_ensures_fail.golden";
    const fs::path run_ensures_fail_golden = dir / "run_ensures_fail.golden";
    const fs::path run_struct_not_runnable_golden = dir / "run_struct_not_runnable.golden";
    const fs::path run_success_out_golden = dir / "run_success.stdout.golden";
    const fs::path run_success_err_golden = dir / "run_success.stderr.golden";
    EnvVarGuard stdlib_root_guard("CURLEE_STDLIB_ROOT");
    ::setenv("CURLEE_STDLIB_ROOT", stdlib_v1_root.string().c_str(), 1);

    const fs::path run_graphics_window_init_failed_out_golden =
        dir / "run_graphics_window_init_failed.stdout.golden";
    const fs::path run_graphics_window_init_failed_err_golden =
        dir / "run_graphics_window_init_failed.stderr.golden";
    const fs::path run_graphics_window_present_failed_out_golden =
        dir / "run_graphics_window_present_failed.stdout.golden";
    const fs::path run_graphics_window_present_failed_err_golden =
        dir / "run_graphics_window_present_failed.stderr.golden";

    try
    {
        if (!run_stderr_case("missing-file", {"curlee", "lex", rel_missing_file.string()},
                             dir / "missing_file.golden", false))
        {
            return 1;
        }

        if (!run_stderr_case("check-requires-divide",
                             {"curlee", "check", rel_requires_divide.string()},
                             dir / "check_requires_divide.golden", false))
        {
            return 1;
        }

        if (!run_stderr_case("check-refinement-implies",
                             {"curlee", "check", rel_refinement_implies.string()},
                             dir / "check_refinement_implies.golden", true))
        {
            return 1;
        }

        if (!run_stderr_case("check-requires-if-path-sensitive",
                             {"curlee", "check", rel_if_path_sensitive.string()},
                             dir / "check_requires_if_path_sensitive.golden", true))
        {
            return 1;
        }

        if (!run_stderr_case("check-requires-while-condition-fact",
                             {"curlee", "check", rel_while_condition_fact.string()},
                             dir / "check_requires_while_condition_fact.golden", true))
        {
            return 1;
        }

        if (!run_stderr_case("check-unknown-name", {"curlee", "check", rel_unknown_name.string()},
                             dir / "check_unknown_name.golden", false))
        {
            return 1;
        }

        if (!run_stderr_case("check-type-error", {"curlee", "check", rel_type_error.string()},
                             dir / "check_type_error.golden", false))
        {
            return 1;
        }

        if (!run_check_match_missing_arm_case(check_match_missing_arm_golden))
        {
            return 1;
        }

        if (!run_check_if_condition_type_error_case(check_if_condition_type_error_golden))
        {
            return 1;
        }

        if (!run_stderr_case("check-struct-ok", {"curlee", "check", rel_struct_ok.string()},
                             dir / "check_struct_ok.golden", true))
        {
            return 1;
        }

        // Front-end Phys<T> support (issue #252): positive fixture passes type checking.
        if (!run_stderr_case("check-phys-mem-ok", {"curlee", "check", rel_phys_mem_ok.string()},
                             dir / "check_phys_mem_ok.golden", true))
        {
            return 1;
        }

        if (!run_stderr_case("check-phys-non-literal-addr",
                             {"curlee", "check", rel_phys_non_literal_addr.string()},
                             dir / "check_phys_non_literal_addr.golden", false))
        {
            return 1;
        }

        if (!run_stderr_case("check-phys-outside-unsafe",
                             {"curlee", "check", rel_phys_outside_unsafe.string()},
                             dir / "check_phys_outside_unsafe.golden", false))
        {
            return 1;
        }

        if (!run_stderr_case("check-phys-missing-cap",
                             {"curlee", "check", rel_phys_missing_cap.string()},
                             dir / "check_phys_missing_cap.golden", false))
        {
            return 1;
        }

        if (!run_stderr_case("check-phys-arithmetic",
                             {"curlee", "check", rel_phys_arithmetic.string()},
                             dir / "check_phys_arithmetic.golden", false))
        {
            return 1;
        }

        if (!run_stderr_case("check-phys-string-element",
                             {"curlee", "check", rel_phys_string_element.string()},
                             dir / "check_phys_string_element.golden", false))
        {
            return 1;
        }

        if (!run_stderr_case("check-phys-read-non-phys",
                             {"curlee", "check", rel_phys_read_non_phys.string()},
                             dir / "check_phys_read_non_phys.golden", false))
        {
            return 1;
        }

        // Verifier: trusted/opaque Phys<T> deref semantics (issue #253). The positive
        // framebuffer fixture must pass with zero obligations; the read-contract fixture must
        // fail with the opaque-value note.
        if (!run_stderr_case("check-phys-framebuffer",
                             {"curlee", "check", rel_phys_framebuffer.string()},
                             dir / "check_phys_framebuffer.golden", true))
        {
            return 1;
        }

        if (!run_stderr_case("check-phys-read-contract",
                             {"curlee", "check", rel_phys_read_contract.string()},
                             dir / "check_phys_read_contract.golden", false))
        {
            return 1;
        }

        if (!run_stderr_case("check-phys-read-requires",
                             {"curlee", "check", rel_phys_read_requires.string()},
                             dir / "check_phys_read_requires.golden", false))
        {
            return 1;
        }

        // x86 port I/O builtins (issue #269/#276): positive constant-port and
        // runtime-port fixtures verify with zero obligations; gate and port-type
        // violations are hard errors; contracts cannot see through opaque port
        // reads (constant or runtime port).
        if (!run_stderr_case("check-io-port-ok", {"curlee", "check", rel_io_port_ok.string()},
                             dir / "check_io_port_ok.golden", true))
        {
            return 1;
        }

        if (!run_stderr_case("check-io-port-runtime-port",
                             {"curlee", "check", rel_io_port_runtime_port.string()},
                             dir / "check_io_port_runtime_port.golden", true))
        {
            return 1;
        }

        // Large Int literals (issue #276 review finding regression guards): the
        // positive fixture verifies that 2^63 (decimal, hex, underscore) and
        // -(2^63) lower to their exact values; the negative fixture proves the
        // verifier still checks (the corrupted-literal bug made this contract
        // pass vacuously with the sign flipped).
        if (!run_stderr_case("check-int-literal-64bit",
                             {"curlee", "check", rel_int_literal_64bit.string()},
                             dir / "check_int_literal_64bit.golden", true))
        {
            return 1;
        }

        if (!run_stderr_case("check-int-literal-64bit-fail",
                             {"curlee", "check", rel_int_literal_64bit_fail.string()},
                             dir / "check_int_literal_64bit_fail.golden", false))
        {
            return 1;
        }

        // Int literals at or above 2^64 (issue #276 review round 2): the
        // positive fixture proves hex and underscore forms of 2^64 lower to
        // their exact value (the old code aborted with an uncaught
        // z3::exception); the negative fixture proves the verifier still
        // checks, with a model showing the correct positive numeral.
        if (!run_stderr_case("check-int-literal-2-64",
                             {"curlee", "check", rel_int_literal_2_64.string()},
                             dir / "check_int_literal_2_64.golden", true))
        {
            return 1;
        }

        if (!run_stderr_case("check-int-literal-2-64-fail",
                             {"curlee", "check", rel_int_literal_2_64_fail.string()},
                             dir / "check_int_literal_2_64_fail.golden", false))
        {
            return 1;
        }

        if (!run_stderr_case("check-io-port-outside-unsafe",
                             {"curlee", "check", rel_io_port_outside_unsafe.string()},
                             dir / "check_io_port_outside_unsafe.golden", false))
        {
            return 1;
        }

        if (!run_stderr_case("check-io-port-missing-cap",
                             {"curlee", "check", rel_io_port_missing_cap.string()},
                             dir / "check_io_port_missing_cap.golden", false))
        {
            return 1;
        }

        if (!run_stderr_case("check-io-port-non-int-port",
                             {"curlee", "check", rel_io_port_non_int_port.string()},
                             dir / "check_io_port_non_int_port.golden", false))
        {
            return 1;
        }

        if (!run_stderr_case("check-io-port-read-contract",
                             {"curlee", "check", rel_io_port_read_contract.string()},
                             dir / "check_io_port_read_contract.golden", false))
        {
            return 1;
        }

        if (!run_stderr_case("check-io-port-read-contract-runtime",
                             {"curlee", "check", rel_io_port_read_contract_runtime.string()},
                             dir / "check_io_port_read_contract_runtime.golden", false))
        {
            return 1;
        }

        if (!run_stderr_case("check-io-port-value-type",
                             {"curlee", "check", rel_io_port_value_type.string()},
                             dir / "check_io_port_value_type.golden", false))
        {
            return 1;
        }

        // Runtime-address physical memory reads (issue #279): the mb2.c
        // multiboot2 tag walk checks cleanly with a runtime base + mutable byte
        // cursor (opaque reads, comparison/bit-test only); a Bool address is
        // rejected by the type checker; a refinement on a read value is rejected
        // (never silently proven) exactly like Phys<T>.read()/port_in*.
        if (!run_stderr_case("check-phys-read-runtime",
                             {"curlee", "check", rel_phys_read_runtime.string()},
                             dir / "check_phys_read_runtime.golden", true))
        {
            return 1;
        }
        if (!run_stderr_case("check-phys-read-runtime-addr",
                             {"curlee", "check", rel_phys_read_runtime_addr.string()},
                             dir / "check_phys_read_runtime_addr.golden", false))
        {
            return 1;
        }
        if (!run_stderr_case("check-phys-read-runtime-contract",
                             {"curlee", "check", rel_phys_read_runtime_contract.string()},
                             dir / "check_phys_read_runtime_contract.golden", false))
        {
            return 1;
        }

        // Runtime-address physical memory writes (issue #285): the fb.c
        // pixel-write pattern checks cleanly with a runtime base + mutable pixel
        // cursor (trusted/opaque side effects); a Bool address and a mismatched
        // value width are rejected by the type checker.
        if (!run_stderr_case("check-phys-write-runtime",
                             {"curlee", "check", rel_phys_write_runtime.string()},
                             dir / "check_phys_write_runtime.golden", true))
        {
            return 1;
        }
        if (!run_stderr_case("check-phys-write-runtime-addr",
                             {"curlee", "check", rel_phys_write_runtime_addr.string()},
                             dir / "check_phys_write_runtime_addr.golden", false))
        {
            return 1;
        }
        if (!run_stderr_case("check-phys-write-runtime-value",
                             {"curlee", "check", rel_phys_write_runtime_value.string()},
                             dir / "check_phys_write_runtime_value.golden", false))
        {
            return 1;
        }

        // Address-of a Curlee-owned fixed-size array (issue #286): the
        // virtio-shaped descriptor fill checks cleanly (stable opaque
        // addresses — two addr_of(q) calls are provably equal — an Int ->
        // U64 widening into a descriptor field, a phys_read_u8 round-trip of
        // an array-index write, and the virtqueue PFN `base >> 12` setup).
        // A scalar target, an indexed element target and use outside `unsafe`
        // are rejected by the type checker; an ensures claiming a specific
        // numeric address is unprovable (the value is trusted/opaque).
        if (!run_stderr_case("check-addr-of", {"curlee", "check", rel_addr_of.string()},
                             dir / "check_addr_of.golden", true))
        {
            return 1;
        }
        if (!run_stderr_case("check-addr-of-scalar",
                             {"curlee", "check", rel_addr_of_scalar.string()},
                             dir / "check_addr_of_scalar.golden", false))
        {
            return 1;
        }
        if (!run_stderr_case("check-addr-of-outside-unsafe",
                             {"curlee", "check", rel_addr_of_outside_unsafe.string()},
                             dir / "check_addr_of_outside_unsafe.golden", false))
        {
            return 1;
        }
        if (!run_stderr_case("check-addr-of-element",
                             {"curlee", "check", rel_addr_of_element.string()},
                             dir / "check_addr_of_element.golden", false))
        {
            return 1;
        }
        if (!run_stderr_case("check-addr-of-opaque",
                             {"curlee", "check", rel_addr_of_opaque.string()},
                             dir / "check_addr_of_opaque.golden", false))
        {
            return 1;
        }

        // Shadowing regression (issue #286 review round 1): the addr_of
        // opaque constant is keyed by BINDING, not name, so two different
        // arrays that share a name (a local shadowing a static, or nested
        // shadowed locals) map to DISTINCT constants. `ensures result == 0`
        // over their difference is therefore unprovable and both shadow
        // fixtures must FAIL check (before the fix they verified and the
        // emitted kernels contradicted the contract at runtime).
        if (!run_stderr_case("check-addr-of-shadow-static",
                             {"curlee", "check", rel_addr_of_shadow_static.string()},
                             dir / "check_addr_of_shadow_static.golden", false))
        {
            return 1;
        }
        if (!run_stderr_case("check-addr-of-shadow-local",
                             {"curlee", "check", rel_addr_of_shadow_local.string()},
                             dir / "check_addr_of_shadow_local.golden", false))
        {
            return 1;
        }
        // Positive controls: shadowing must NOT leak across scopes (an
        // addr_of(q) before and after a nested shadow is the same static
        // binding, so equality is provable), and the honest shadowing pattern
        // (no contract on the address difference) must check cleanly.
        if (!run_stderr_case("check-addr-of-shadow-scoped",
                             {"curlee", "check", rel_addr_of_shadow_scoped.string()},
                             dir / "check_addr_of_shadow_scoped.golden", true))
        {
            return 1;
        }
        if (!run_stderr_case("check-addr-of-shadow-honest",
                             {"curlee", "check", rel_addr_of_shadow_honest.string()},
                             dir / "check_addr_of_shadow_honest.golden", true))
        {
            return 1;
        }

        // Checked pointers (issue #340, first fragment): an out-of-bounds
        // read, a cross-object comparison/difference, and a use after the
        // owner's scope has exited all fail with span-precise diagnostics.
        if (!run_stderr_case("check-ptr-oob-read",
                             {"curlee", "check", rel_ptr_oob_read.string()},
                             dir / "check_ptr_oob_read.golden", false))
        {
            return 1;
        }
        if (!run_stderr_case("check-ptr-cross-object",
                             {"curlee", "check", rel_ptr_cross_object.string()},
                             dir / "check_ptr_cross_object.golden", false))
        {
            return 1;
        }
        if (!run_stderr_case("check-ptr-scope-escape",
                             {"curlee", "check", rel_ptr_scope_escape.string()},
                             dir / "check_ptr_scope_escape.golden", false))
        {
            return 1;
        }

        // Unsigned widening / comparisons / bitwise on port reads (issue #274):
        // the putc_driver busy-wait, vbe readback validation, and the
        // division-vs-bitwise glyph equivalence all check cleanly, while
        // contracts still cannot see through the opaque reads.
        if (!run_stderr_case("check-unsigned-inspect",
                             {"curlee", "check", rel_unsigned_inspect.string()},
                             dir / "check_unsigned_inspect.golden", true))
        {
            return 1;
        }

        // U64 construction from Int/literal (issue #277): Int -> U64 widening
        // in `let` and struct fields, U64 literal adaptation, and U64 == U64
        // comparisons all check cleanly; a literal at or above 2^32 is
        // rejected as out of range rather than silently truncated.
        if (!run_stderr_case("check-u64-widen",
                             {"curlee", "check", rel_u64_widen.string()},
                             dir / "check_u64_widen.golden", true))
        {
            return 1;
        }
        if (!run_stderr_case("check-u64-widen-oob",
                             {"curlee", "check", rel_u64_widen_oob.string()},
                             dir / "check_u64_widen_oob.golden", false))
        {
            return 1;
        }

        if (!run_stderr_case("run-requires-divide", {"curlee", "run", rel_requires_divide.string()},
                             dir / "run_requires_divide.golden", false))
        {
            return 1;
        }

        if (!run_stderr_case("check-ensures-fail", {"curlee", "check", rel_ensures_fail.string()},
                             dir / "check_ensures_fail.golden", false))
        {
            return 1;
        }

        // Extern functions (issue #256): `curlee check` passes (exit 0) with the
        // "extern boundary: contract assumed, not verified" Note rendered.
        if (!run_stderr_case("check-extern-assumed",
                             {"curlee", "check", rel_extern_assumed.string()},
                             dir / "check_extern_assumed.golden", true))
        {
            return 1;
        }

        // `curlee run` on a program containing extern functions is rejected by
        // the VM with a clear diagnostic (non-zero exit).
        if (!run_stderr_case("run-extern-vm-reject", {"curlee", "run", rel_extern_assumed.string()},
                             dir / "run_extern_vm_reject.golden", false))
        {
            return 1;
        }

        if (!run_stderr_case("run-ensures-fail", {"curlee", "run", rel_ensures_fail.string()},
                             dir / "run_ensures_fail.golden", false))
        {
            return 1;
        }

        if (!run_stderr_case("run-struct-not-runnable", {"curlee", "run", rel_struct_ok.string()},
                             dir / "run_struct_not_runnable.golden", true))
        {
            return 1;
        }

        if (!run_stderr_case("run-missing-stdout-cap",
                             {"curlee", "run", rel_run_missing_stdout_cap.string()},
                             dir / "run_missing_stdout_cap.golden", false))
        {
            return 1;
        }

        if (!run_stderr_case("run-missing-tty-cap",
                             {"curlee", "run", rel_run_missing_tty_cap.string()},
                             dir / "run_missing_tty_cap.golden", false))
        {
            return 1;
        }

        if (!run_stderr_case("run-missing-stdin-cap-json",
                             {"curlee", "run", "--diag-format", "json", rel_run_read_line.string()},
                             dir / "run_missing_stdin_cap.json.golden", false))
        {
            return 1;
        }

        if (!run_stdio_case(
                "run-tty-order", {"curlee", "run", "--cap", "io.tty", rel_run_tty_order.string()},
                dir / "run_tty_order.stdout.golden", dir / "run_tty_order.stderr.golden", true))
        {
            return 1;
        }

        if (!run_stdio_case(
                "run-with-stdout-cap",
                {"curlee", "run", "--cap", "io.stdout", rel_run_missing_stdout_cap.string()},
                dir / "run_with_stdout_cap.stdout.golden",
                dir / "run_with_stdout_cap.stderr.golden", true))
        {
            return 1;
        }

        if (!run_stdio_case("run-success", {"curlee", "run", rel_run_success.string()},
                            dir / "run_success.stdout.golden", dir / "run_success.stderr.golden",
                            true))
        {
            return 1;
        }

        // Assignment statements execute in the VM (issue #268): the bounded-sum
        // loop + straight-line reassignment yield 6 + 2 = 8.
        if (!run_stdio_case("run-assign", {"curlee", "run", rel_run_assign.string()},
                            dir / "run_assign.stdout.golden", dir / "run_assign.stderr.golden",
                            true))
        {
            return 1;
        }

        // Module-level mutable state runs in the VM (issue #287): the scalar
        // statics live in persistent low slots of the locals array, so
        // separate function calls observe each other's mutations (bump/bump/
        // peek/bump -> 1,2,2,3 => 1223). If the statics were re-initialized
        // per call, peek() would see 0 and the result would differ.
        if (!run_stdio_case("run-global-state", {"curlee", "run", rel_run_global_state.string()},
                            dir / "run_global_state.stdout.golden",
                            dir / "run_global_state.stderr.golden", true))
        {
            return 1;
        }

        // Error handling and collections (issue #390): the happy path
        // verifies cleanly (empty stderr), `?` in a lowered position and
        // contracts mentioning a container fail closed, ghost `?` is
        // rejected, and the fuel bound accounts the `?` lowering.
        if (!run_stderr_case("check-issue390-ok", {"curlee", "check", rel_issue390_ok.string()},
                             dir / "check_issue390_ok.golden", true))
        {
            return 1;
        }
        if (!run_stderr_case("check-issue390-fuel-ok", {"curlee", "check", rel_issue390_fuel_ok.string()},
                             dir / "check_issue390_fuel_ok.golden", true))
        {
            return 1;
        }
        if (!run_stderr_case("check-issue390-try-position",
                             {"curlee", "check", rel_issue390_try_position.string()},
                             dir / "check_issue390_try_position.golden", false))
        {
            return 1;
        }
        if (!run_stderr_case("check-issue390-option-contract",
                             {"curlee", "check", rel_issue390_option_contract.string()},
                             dir / "check_issue390_option_contract.golden", false))
        {
            return 1;
        }
        if (!run_stderr_case("check-issue390-ghost-try",
                             {"curlee", "check", rel_issue390_ghost_try.string()},
                             dir / "check_issue390_ghost_try.golden", false))
        {
            return 1;
        }
        if (!run_stderr_case("check-issue390-fuel-low",
                             {"curlee", "check", rel_issue390_fuel_low.string()},
                             dir / "check_issue390_fuel_low.golden", false))
        {
            return 1;
        }
        if (!run_stderr_case("check-issue390-fuel-unknown",
                             {"curlee", "check", rel_issue390_fuel_unknown.string()},
                             dir / "check_issue390_fuel_unknown.golden", false))
        {
            return 1;
        }
        // The happy path runs: map lookup doubled plus the bumped option
        // plus the string vec length yield 38 + 3 + 1 = 42.
        if (!run_stdio_case("run-issue390-ok", {"curlee", "run", rel_issue390_run_ok.string()},
                            dir / "run_issue390_ok.stdout.golden",
                            dir / "run_issue390_ok.stderr.golden", true))
        {
            return 1;
        }
        if (!run_stderr_case("run-issue390-unwrap-none",
                             {"curlee", "run", rel_issue390_unwrap_none.string()},
                             dir / "run_issue390_unwrap_none.stderr.golden", false))
        {
            return 1;
        }
        if (!run_stderr_case("run-issue390-map-missing",
                             {"curlee", "run", rel_issue390_map_missing.string()},
                             dir / "run_issue390_map_missing.stderr.golden", false))
        {
            return 1;
        }

        if (!run_stdio_case("run-success-with-cap",
                            {"curlee", "run", "--cap", "python.ffi", rel_run_success.string()},
                            dir / "run_success.stdout.golden", dir / "run_success.stderr.golden",
                            true))
        {
            return 1;
        }

        if (!run_stdio_case_with_stdin(
                "run-read-line-success",
                {"curlee", "run", "--cap", "io.stdin", rel_run_read_line.string()},
                "hello from stdin\n", dir / "run_read_line.stdout.golden",
                dir / "run_read_line.stderr.golden", true))
        {
            return 1;
        }

        if (!run_stdio_case_with_stdin(
                "run-read-line-eof",
                {"curlee", "run", "--cap", "io.stdin", rel_run_read_line.string()}, "",
                dir / "run_read_line_eof.stdout.golden", dir / "run_read_line_eof.stderr.golden",
                true))
        {
            return 1;
        }

        if (!run_stderr_case_with_stdin("run-read-line-over-limit-json",
                                        {"curlee", "run", "--cap", "io.stdin", "--diag-format",
                                         "json", rel_run_read_line_over_limit.string()},
                                        std::string(4097, 'a') + "\n",
                                        dir / "run_read_line_over_limit.json.golden", false))
        {
            return 1;
        }

        // Graphics backend init failure surfaces deterministic runtime diagnostic.
        {
            (void)setenv("CURLEE_GFX_WINDOW_INIT_FAIL", "1", 1);

            const std::string rel_path = "tests/fixtures/run_success.curlee";
            const std::vector<std::string> argv_storage = {
                "curlee", "run", "--graphics=window", "--cap", "gfx.window", rel_path};
            if (!run_run_python_ffi_case(argv_storage, run_graphics_window_init_failed_out_golden,
                                         run_graphics_window_init_failed_err_golden,
                                         "run-graphics-window-init-failed", 1))
            {
                return 1;
            }

            (void)unsetenv("CURLEE_GFX_WINDOW_INIT_FAIL");
        }

        // Graphics backend present failure surfaces deterministic runtime diagnostic.
        {
            (void)setenv("CURLEE_GFX_WINDOW_PRESENT_FAIL", "1", 1);

            const std::string rel_path = "tests/fixtures/run_success.curlee";
            const std::vector<std::string> argv_storage = {
                "curlee", "run", "--graphics=window", "--cap", "gfx.window", rel_path};
            if (!run_run_python_ffi_case(argv_storage,
                                         run_graphics_window_present_failed_out_golden,
                                         run_graphics_window_present_failed_err_golden,
                                         "run-graphics-window-present-failed", 1))
            {
                return 1;
            }

            (void)unsetenv("CURLEE_GFX_WINDOW_PRESENT_FAIL");
        }

        // Static fuel bounds / WCET (issue #262) diagnostics.
        if (!run_stderr_case("check-fuel-straightline-ok",
                             {"curlee", "check", rel_fuel_straightline_ok.string()},
                             dir / "check_fuel_straightline_ok.golden", true))
        {
            return 1;
        }
        if (!run_stderr_case("check-fuel-straightline-low",
                             {"curlee", "check", rel_fuel_straightline_low.string()},
                             dir / "check_fuel_straightline_low.golden", false))
        {
            return 1;
        }
        if (!run_stderr_case("check-fuel-loop-no-decreases",
                             {"curlee", "check", rel_fuel_loop_no_decreases.string()},
                             dir / "check_fuel_loop_no_decreases.golden", false))
        {
            return 1;
        }
        if (!run_stderr_case("check-fuel-callgraph-ok",
                             {"curlee", "check", rel_fuel_callgraph_ok.string()},
                             dir / "check_fuel_callgraph_ok.golden", true))
        {
            return 1;
        }
        if (!run_stderr_case("check-fuel-callgraph-low",
                             {"curlee", "check", rel_fuel_callgraph_low.string()},
                             dir / "check_fuel_callgraph_low.golden", false))
        {
            return 1;
        }
        if (!run_stderr_case("check-fuel-extern-ok",
                             {"curlee", "check", rel_fuel_extern_ok.string()},
                             dir / "check_fuel_extern_ok.golden", true))
        {
            return 1;
        }
        if (!run_stderr_case("check-fuel-extern-missing",
                             {"curlee", "check", rel_fuel_extern_missing.string()},
                             dir / "check_fuel_extern_missing.golden", false))
        {
            return 1;
        }
        if (!run_stderr_case("check-fuel-loop-shadowed-variant",
                             {"curlee", "check", rel_fuel_loop_shadowed_variant.string()},
                             dir / "check_fuel_loop_shadowed_variant.golden", false))
        {
            return 1;
        }
        if (!run_stderr_case("check-fuel-nested-call-low",
                             {"curlee", "check", rel_fuel_nested_call_low.string()},
                             dir / "check_fuel_nested_call_low.golden", false))
        {
            return 1;
        }
        if (!run_stderr_case("check-fuel-recursive",
                             {"curlee", "check", rel_fuel_recursive.string()},
                             dir / "check_fuel_recursive.golden", false))
        {
            return 1;
        }
        // Runtime-address physical writes (issue #285): regression for the
        // review finding that RuntimePhysWriteExpr fell through to the leaf
        // default (0 instructions). The write is now priced addr + value + 1,
        // so fuel 1 must fail and fuel 4 must pass.
        if (!run_stderr_case("check-fuel-phys-write-low",
                             {"curlee", "check", rel_fuel_phys_write_low.string()},
                             dir / "check_fuel_phys_write_low.golden", false))
        {
            return 1;
        }
        if (!run_stderr_case("check-fuel-phys-write-ok",
                             {"curlee", "check", rel_fuel_phys_write_ok.string()},
                             dir / "check_fuel_phys_write_ok.golden", true))
        {
            return 1;
        }

        // Assignment statements (issue #268) diagnostics.
        if (!run_stderr_case("check-assign-bounded-sum",
                             {"curlee", "check", rel_assign_bounded_sum.string()},
                             dir / "check_assign_bounded_sum.golden", true))
        {
            return 1;
        }
        if (!run_stderr_case("check-assign-type-mismatch",
                             {"curlee", "check", rel_assign_type_mismatch.string()},
                             dir / "check_assign_type_mismatch.golden", false))
        {
            return 1;
        }
        if (!run_stderr_case("check-assign-unknown",
                             {"curlee", "check", rel_assign_unknown.string()},
                             dir / "check_assign_unknown.golden", false))
        {
            return 1;
        }
        if (!run_stderr_case("check-assign-param",
                             {"curlee", "check", rel_assign_param.string()},
                             dir / "check_assign_param.golden", false))
        {
            return 1;
        }
        if (!run_stderr_case("check-assign-shadowed-invariant",
                             {"curlee", "check", rel_assign_shadowed_invariant.string()},
                             dir / "check_assign_shadowed_invariant.golden", false))
        {
            return 1;
        }
        // Regression for the #268 rework: the loop post-state carries the
        // loop-carried bindings into the continuation, so a false postcondition
        // over the final value is rejected (previously verified vacuously).
        if (!run_stderr_case("check-assign-loop-poststate",
                             {"curlee", "check", rel_assign_loop_poststate.string()},
                             dir / "check_assign_loop_poststate.golden", false))
        {
            return 1;
        }

        // Fixed-size arrays (issue #278) diagnostics.
        // Acceptance #1-#4 pass: `[T; N]` + indexed read/write, the fb.c
        // tool_queue ring pattern, rx_buf_state-style U8 bookkeeping, bounded
        // symbolic indices via loop invariants, read-over-write coherence.
        if (!run_stderr_case("check-array-ring",
                             {"curlee", "check", rel_array_ring.string()},
                             dir / "check_array_ring.golden", true))
        {
            return 1;
        }

        // Relational equivalence (issue #264, M5): `equiv` declarations
        // verify by product construction; a planted behavioral
        // difference fails with a span-precise counterexample; the
        // `ensures result == old_sum(v)` relational clause proves when
        // bodies agree and fails when they differ; two stateful
        // transfer versions are proven equivalent; loops fail closed
        // until loop invariants land (issue #261).
        if (!run_stderr_case("check-equiv-straightline-ok",
                             {"curlee", "check", rel_equiv_ok.string()},
                             dir / "check_equiv_straightline_ok.golden",
                             true))
        {
            return 1;
        }
        if (!run_stderr_case("check-equiv-off-by-one",
                             {"curlee", "check",
                              rel_equiv_off_by_one.string()},
                             dir / "check_equiv_off_by_one.golden", false))
        {
            return 1;
        }
        if (!run_stderr_case("check-equiv-ensures-ghost-fn-ok",
                             {"curlee", "check", rel_equiv_ghost_ok.string()},
                             dir / "check_equiv_ensures_ghost_fn_ok.golden",
                             true))
        {
            return 1;
        }
        if (!run_stderr_case("check-equiv-ensures-ghost-fn-fail",
                             {"curlee", "check",
                              rel_equiv_ghost_fail.string()},
                             dir / "check_equiv_ensures_ghost_fn_fail.golden",
                             false))
        {
            return 1;
        }
        if (!run_stderr_case("check-equiv-stateful-transfer-ok",
                             {"curlee", "check",
                              rel_equiv_transfer_ok.string()},
                             dir / "check_equiv_stateful_transfer_ok.golden",
                             true))
        {
            return 1;
        }
        if (!run_stderr_case("check-equiv-loop-unsupported",
                             {"curlee", "check", rel_equiv_loop.string()},
                             dir / "check_equiv_loop_unsupported.golden",
                             false))
        {
            return 1;
        }
        // Acceptance #2: a constant out-of-bounds index is rejected (read and
        // write), never silently compiled to C.
        if (!run_stderr_case("check-array-oob-const",
                             {"curlee", "check", rel_array_oob_const.string()},
                             dir / "check_array_oob_const.golden", false))
        {
            return 1;
        }
        // A constant negative index is always out of bounds.
        if (!run_stderr_case("check-array-oob-neg",
                             {"curlee", "check", rel_array_oob_neg.string()},
                             dir / "check_array_oob_neg.golden", false))
        {
            return 1;
        }
        // A symbolic index with no bounding facts cannot be proven in 0..N-1:
        // the verifier's per-access bounds obligation fails with a model note.
        if (!run_stderr_case("check-array-oob-unproven",
                             {"curlee", "check", rel_array_oob_unproven.string()},
                             dir / "check_array_oob_unproven.golden", false))
        {
            return 1;
        }
        // Issue #313: returning an indexed element directly, without an
        // `ensures` clause, must not bypass the same bounds obligation.
        if (!run_stderr_case("check-array-oob-return-unproven",
                             {"curlee", "check",
                              rel_array_oob_return_unproven.string()},
                             dir / "check_array_oob_return_unproven.golden",
                             false))
        {
            return 1;
        }
        // MVP rejection diagnostics: length mismatch, element-type mismatch on
        // write, multi-dimensional indexing, bare-array-as-value, arrays in
        // struct fields / params / return types / ghost snapshots, and
        // unsupported element types (Bool).
        if (!run_stderr_case("check-array-len-mismatch",
                             {"curlee", "check", rel_array_len_mismatch.string()},
                             dir / "check_array_len_mismatch.golden", false))
        {
            return 1;
        }
        if (!run_stderr_case("check-array-elem-mismatch",
                             {"curlee", "check", rel_array_elem_mismatch.string()},
                             dir / "check_array_elem_mismatch.golden", false))
        {
            return 1;
        }
        if (!run_stderr_case("check-array-reject-multi",
                             {"curlee", "check", rel_array_reject_multi.string()},
                             dir / "check_array_reject_multi.golden", false))
        {
            return 1;
        }
        if (!run_stderr_case("check-array-reject-bare",
                             {"curlee", "check", rel_array_reject_bare.string()},
                             dir / "check_array_reject_bare.golden", false))
        {
            return 1;
        }
        if (!run_stderr_case("check-array-reject-field",
                             {"curlee", "check", rel_array_reject_field.string()},
                             dir / "check_array_reject_field.golden", false))
        {
            return 1;
        }
        if (!run_stderr_case("check-array-reject-param",
                             {"curlee", "check", rel_array_reject_param.string()},
                             dir / "check_array_reject_param.golden", false))
        {
            return 1;
        }
        if (!run_stderr_case("check-array-reject-return",
                             {"curlee", "check", rel_array_reject_return.string()},
                             dir / "check_array_reject_return.golden", false))
        {
            return 1;
        }
        if (!run_stderr_case("check-array-reject-ghost",
                             {"curlee", "check", rel_array_reject_ghost.string()},
                             dir / "check_array_reject_ghost.golden", false))
        {
            return 1;
        }
        if (!run_stderr_case("check-array-reject-unsupported-elem",
                             {"curlee", "check", rel_array_reject_unsupported_elem.string()},
                             dir / "check_array_reject_unsupported_elem.golden", false))
        {
            return 1;
        }
        // Fixed-size arrays run in the VM (issue #300): the local-array
        // fixture covers `[T; N]` declarations, indexed element write/read and
        // a symbolic loop-carried index under the verifier's per-access bounds
        // obligation; the static-array fixture is the exact issue repro
        // (`static buf: [Int; 4] = [0; 4]; buf[0] = 42; return buf[0];` -> 42).
        // Both are positive `curlee run` cases (they return 42).
        if (!run_stdio_case("run-array-vm", {"curlee", "run", rel_run_array_vm.string()},
                            dir / "run_array_vm.stdout.golden",
                            dir / "run_array_vm.stderr.golden", true))
        {
            return 1;
        }
        if (!run_stdio_case("run-static-array-vm",
                            {"curlee", "run", rel_run_static_array_vm.string()},
                            dir / "run_static_array_vm.stdout.golden",
                            dir / "run_static_array_vm.stderr.golden", true))
        {
            return 1;
        }
        // Memory budget (issue #379): a tiny `--max-memory` stops the
        // 8-element array allocation with `out of memory` (exit 1), while
        // the default budget runs the same fixture cleanly (result 42).
        if (!run_stdio_case("run-memory-budget",
                            {"curlee", "run", "--max-memory", "16",
                             rel_run_memory_budget.string()},
                            dir / "run_memory_budget.stdout.golden",
                            dir / "run_memory_budget.stderr.golden", false))
        {
            return 1;
        }
        if (!run_stdio_case("run-memory-budget-ok",
                            {"curlee", "run",
                             rel_run_memory_budget.string()},
                            dir / "run_memory_budget_ok.stdout.golden",
                            dir / "run_memory_budget_ok.stderr.golden", true))
        {
            return 1;
        }

        // External-linkage module state (issue #297) diagnostics. The extern
        // static form passes `check` with the same validation as a `static`
        // (types, literal initializer, root-scope uniqueness; reads from
        // function bodies resolve through the normal globals path), and `run`
        // rejects it as freestanding-only — the VM has no external
        // code/linker to honor the linkage contract (mirroring extern
        // functions).
        if (!run_stderr_case("check-extern-static-ok",
                             {"curlee", "check", rel_extern_static_ok.string()},
                             dir / "check_extern_static_ok.golden", true))
        {
            return 1;
        }
        if (!run_stderr_case("check-extern-static-non-literal",
                             {"curlee", "check", rel_extern_static_non_literal.string()},
                             dir / "check_extern_static_non_literal.golden", false))
        {
            return 1;
        }
        if (!run_stderr_case("run-extern-static-vm-reject",
                             {"curlee", "run", rel_run_extern_static_vm_reject.string()},
                             dir / "run_extern_static_vm_reject.golden", false))
        {
            return 1;
        }

        // Module-level mutable state (issue #287) diagnostics.
        // Acceptance criteria 1-4 pass (see check_static_state.curlee): a
        // module-level scalar and [T; N] array are declared, read, and
        // reassigned from multiple functions; the net_stack.c shape (scalar
        // phase/seq/port fields + a 256-byte response buffer) and the
        // vbe_state.c shape (a probe writing 4 scalar globals, read later by
        // a separate function) are expressible end-to-end.
        if (!run_stderr_case("check-static-state",
                             {"curlee", "check", rel_static_state.string()},
                             dir / "check_static_state.golden", true))
        {
            return 1;
        }
        // The verifier story is explicit (MVP scope): module-level state is
        // opaque per function (a fresh uninterpreted symbol per global), so
        // contracts mentioning a global are rejected with a hard diagnostic
        // rather than silently modeled — ensures, requires, and loop
        // invariants all get the module-state message.
        if (!run_stderr_case("check-static-contract-global",
                             {"curlee", "check", rel_static_contract_global.string()},
                             dir / "check_static_contract_global.golden", false))
        {
            return 1;
        }
        if (!run_stderr_case("check-static-requires-global",
                             {"curlee", "check", rel_static_requires_global.string()},
                             dir / "check_static_requires_global.golden", false))
        {
            return 1;
        }
        if (!run_stderr_case("check-static-invariant-global",
                             {"curlee", "check", rel_static_invariant_global.string()},
                             dir / "check_static_invariant_global.golden", false))
        {
            return 1;
        }
        // Front-end diagnostics: literal-only initializers, declared-type
        // matching (same adaptation rules as `let`), root-scope duplicates,
        // MVP type gate, array repeat-length matching, and the unsigned
        // scalar `let`-mirror rule (`static p: U8 = 0;` is rejected — only
        // U64 scalars and unsigned ARRAYS accept literals).
        if (!run_stderr_case("check-static-type-mismatch",
                             {"curlee", "check", rel_static_type_mismatch.string()},
                             dir / "check_static_type_mismatch.golden", false))
        {
            return 1;
        }
        if (!run_stderr_case("check-static-non-literal",
                             {"curlee", "check", rel_static_non_literal.string()},
                             dir / "check_static_non_literal.golden", false))
        {
            return 1;
        }
        if (!run_stderr_case("check-static-duplicate",
                             {"curlee", "check", rel_static_duplicate.string()},
                             dir / "check_static_duplicate.golden", false))
        {
            return 1;
        }
        if (!run_stderr_case("check-static-fn-conflict",
                             {"curlee", "check", rel_static_fn_conflict.string()},
                             dir / "check_static_fn_conflict.golden", false))
        {
            return 1;
        }
        if (!run_stderr_case("check-static-unsupported-type",
                             {"curlee", "check", rel_static_unsupported_type.string()},
                             dir / "check_static_unsupported_type.golden", false))
        {
            return 1;
        }
        if (!run_stderr_case("check-static-array-len-mismatch",
                             {"curlee", "check", rel_static_array_len_mismatch.string()},
                             dir / "check_static_array_len_mismatch.golden", false))
        {
            return 1;
        }
        if (!run_stderr_case("check-static-array-not-repeat",
                             {"curlee", "check", rel_static_array_not_repeat.string()},
                             dir / "check_static_array_not_repeat.golden", false))
        {
            return 1;
        }
        if (!run_stderr_case("check-static-u8-scalar",
                             {"curlee", "check", rel_static_u8_scalar.string()},
                             dir / "check_static_u8_scalar.golden", false))
        {
            return 1;
        }
        // Global arrays are still bounds-checked exactly like local arrays:
        // the VALUE of a global is opaque across calls, but a constant
        // out-of-bounds write is never silently compiled to C.
        if (!run_stderr_case("check-static-oob",
                             {"curlee", "check", rel_static_oob.string()},
                             dir / "check_static_oob.golden", false))
        {
            return 1;
        }

        // ------------------------------------------------------------------
        // Build-time constant-array ingestion (issue #306 track 1, implemented
        // as issue #311, phase I-A — integer element kinds only).
        //
        // Every rejection below is a span-precise HARD error with no partial
        // ingest: the reader validates the `.npy` v1.0 accepted subset, then the
        // resolver-level pass compares the declared `[T; N]` against the blob
        // (element kind, then shape), enforces the element/byte ceilings and the
        // `[U64; N]` value domain, and the VM path enforces its u16
        // constant-index ceiling.
        //
        // The value round trip is asserted here (`run_ingest_u8_16` prints a
        // value derived from several elements), because the `tests/run` harness
        // only asserts success.
        //
        // Golden files: ingest_wrong_position.golden, ingest_non_literal.golden,
        // ingest_missing_file.golden, ingest_unsafe_path.golden,
        // ingest_absolute_path.golden, ingest_bad_magic.golden,
        // ingest_bad_version.golden, ingest_bad_dtype.golden,
        // ingest_fortran.golden, ingest_rank3.golden, ingest_truncated.golden,
        // ingest_trailing.golden, ingest_shape_mismatch.golden,
        // ingest_kind_mismatch.golden, ingest_too_many_elements.golden,
        // ingest_too_many_bytes.golden, ingest_u64_over_2_32.golden,
        // ingest_u64_over_2_63.golden, ingest_u64_ok.golden,
        // ingest_define_len_ok.golden, ingest_define_len_mismatch.golden,
        // run_ingest_u8_16.stdout.golden, run_ingest_u8_16.stderr.golden,
        // run_ingest_kinds.stdout.golden, run_ingest_kinds.stderr.golden,
        // run_ingest_u8_5000.stdout.golden, run_ingest_u8_5000.stderr.golden,
        // run_vm_ceiling.stderr.golden.
        // ------------------------------------------------------------------
        auto ingest_check = [&](const std::string& case_name, const std::string& fixture,
                                const fs::path& golden) -> bool
        {
            return run_stderr_case("ingest-" + case_name,
                                   {"curlee", "check", (ingest_dir / fixture).string()}, golden,
                                   false);
        };

        // Positional and argument-shape errors.
        if (!ingest_check("wrong-position", "check_ingest_wrong_position.curlee",
                          dir / "ingest_wrong_position.golden"))
        {
            return 1;
        }
        if (!ingest_check("non-literal", "check_ingest_non_literal.curlee",
                          dir / "ingest_non_literal.golden"))
        {
            return 1;
        }
        // Path resolution: missing file, `..` escape, absolute path.
        if (!ingest_check("missing-file", "check_ingest_missing_file.curlee",
                          dir / "ingest_missing_file.golden"))
        {
            return 1;
        }
        if (!ingest_check("unsafe-path", "check_ingest_unsafe_path.curlee",
                          dir / "ingest_unsafe_path.golden"))
        {
            return 1;
        }
        if (!ingest_check("absolute-path", "check_ingest_absolute_path.curlee",
                          dir / "ingest_absolute_path.golden"))
        {
            return 1;
        }
        // Robustness (issue #311 I-A): a path resolving to a directory must be a
        // span-precise hard error, never a process abort.
        if (!ingest_check("directory", "check_ingest_directory.curlee",
                          dir / "ingest_directory.golden"))
        {
            return 1;
        }
        // Leniency: the trailing comma NumPy emits is tolerated (empty stderr).
        if (!run_stderr_case("ingest-trailing-comma",
                             {"curlee", "check",
                              (ingest_dir / "check_ingest_trailing_comma.curlee").string()},
                             dir / "ingest_trailing_comma.golden", true))
        {
            return 1;
        }
        // Strictness: a CRLF-terminated header is outside the accepted subset.
        if (!ingest_check("crlf-header", "check_ingest_crlf_header.curlee",
                          dir / "ingest_crlf_header.golden"))
        {
            return 1;
        }
        // Diagnostics: a raw non-printable descriptor byte is escaped.
        if (!ingest_check("bad-descriptor-bytes", "check_ingest_bad_descriptor_bytes.curlee",
                          dir / "ingest_bad_descriptor_bytes.golden"))
        {
            return 1;
        }
        // Format subset: magic, version, descriptor, order, rank.
        if (!ingest_check("bad-magic", "check_ingest_bad_magic.curlee",
                          dir / "ingest_bad_magic.golden"))
        {
            return 1;
        }
        if (!ingest_check("bad-version", "check_ingest_bad_version.curlee",
                          dir / "ingest_bad_version.golden"))
        {
            return 1;
        }
        if (!ingest_check("bad-dtype", "check_ingest_bad_dtype.curlee",
                          dir / "ingest_bad_dtype.golden"))
        {
            return 1;
        }
        if (!ingest_check("fortran", "check_ingest_fortran.curlee",
                          dir / "ingest_fortran.golden"))
        {
            return 1;
        }
        if (!ingest_check("rank3", "check_ingest_rank3.curlee", dir / "ingest_rank3.golden"))
        {
            return 1;
        }
        // Payload length: truncated / over-long.
        if (!ingest_check("truncated", "check_ingest_truncated.curlee",
                          dir / "ingest_truncated.golden"))
        {
            return 1;
        }
        if (!ingest_check("trailing", "check_ingest_trailing.curlee",
                          dir / "ingest_trailing.golden"))
        {
            return 1;
        }
        // Declared-vs-blob agreement: shape and element kind.
        if (!ingest_check("shape-mismatch", "check_ingest_shape_mismatch.curlee",
                          dir / "ingest_shape_mismatch.golden"))
        {
            return 1;
        }
        if (!ingest_check("kind-mismatch", "check_ingest_kind_mismatch.curlee",
                          dir / "ingest_kind_mismatch.golden"))
        {
            return 1;
        }
        // Ceilings, stated in elements AND bytes.
        if (!ingest_check("too-many-elements", "check_ingest_too_many_elements.curlee",
                          dir / "ingest_too_many_elements.golden"))
        {
            return 1;
        }
        if (!ingest_check("too-many-bytes", "check_ingest_too_many_bytes.curlee",
                          dir / "ingest_too_many_bytes.golden"))
        {
            return 1;
        }
        // The `[U64; N]` value domain.
        if (!ingest_check("u64-over-2-32", "check_ingest_u64_over_2_32.curlee",
                          dir / "ingest_u64_over_2_32.golden"))
        {
            return 1;
        }
        if (!ingest_check("u64-over-2-63", "check_ingest_u64_over_2_63.curlee",
                          dir / "ingest_u64_over_2_63.golden"))
        {
            return 1;
        }
        // The accepted top of the `[U64; N]` domain checks cleanly (empty stderr).
        if (!run_stderr_case("ingest-u64-ok",
                             {"curlee", "check", (ingest_dir / "check_ingest_u64.curlee").string()},
                             dir / "ingest_u64_ok.golden", true))
        {
            return 1;
        }
        // A `--define`-folded `N` (issue #296 rules): the blob must match the
        // FOLDED value. The goldens are ingest_define_len_ok.golden (empty) and
        // ingest_define_len_mismatch.golden.
        if (!run_stderr_case(
                "ingest-define-len-ok",
                {"curlee", "check", "--define", "W_LEN=16",
                 (ingest_dir / "check_ingest_define_len.curlee").string()},
                dir / "ingest_define_len_ok.golden", true))
        {
            return 1;
        }
        if (!run_stderr_case(
                "ingest-define-len-mismatch",
                {"curlee", "check", "--define", "W_LEN=15",
                 (ingest_dir / "check_ingest_define_len.curlee").string()},
                dir / "ingest_define_len_mismatch.golden", false))
        {
            return 1;
        }
        // The round trip: the printed line IS the value assertion.
        if (!run_stdio_case("run-ingest-u8-16",
                            {"curlee", "run", (ingest_dir / "run_ingest_u8_16.curlee").string()},
                            dir / "run_ingest_u8_16.stdout.golden",
                            dir / "run_ingest_u8_16.stderr.golden", true))
        {
            return 1;
        }
        // Every accepted integer element kind, plus a rank-2 blob (row-major
        // flattening) and a negative `<i8` element.
        if (!run_stdio_case("run-ingest-kinds",
                            {"curlee", "run", (ingest_dir / "run_ingest_kinds.curlee").string()},
                            dir / "run_ingest_kinds.stdout.golden",
                            dir / "run_ingest_kinds.stderr.golden", true))
        {
            return 1;
        }
        // 5000 elements: ingestion is NOT subject to the 4096-element
        // repeat-list cap. `--fuel` is raised because the VM's array lowering is
        // per-element (the same per-element cost that produces the ceiling).
        if (!run_stdio_case("run-ingest-u8-5000",
                            {"curlee", "run", "--fuel", "400000",
                             (ingest_dir / "run_ingest_u8_5000.curlee").string()},
                            dir / "run_ingest_u8_5000.stdout.golden",
                            dir / "run_ingest_u8_5000.stderr.golden", true))
        {
            return 1;
        }
        // 40000 elements: above the u16 constant-index ceiling (32766), so the
        // VM path must REPORT it rather than wrap the constant index silently.
        if (!run_stderr_case("run-vm-ceiling",
                             {"curlee", "run", (ingest_dir / "run_vm_ceiling.curlee").string()},
                             dir / "run_vm_ceiling.stderr.golden", false))
        {
            return 1;
        }

        // Floating-point support (issue #305). The positive fixture checks
        // cleanly (the verifier models no float value, and nothing asks it to);
        // F2 made it RUN and EMIT; every out-of-scope float construct is still a
        // hard error (the `reject` cases below).
        if (!run_stderr_case("check-float-ok", {"curlee", "check", rel_float_ok.string()},
                             dir / "check_float_ok.golden", true))
        {
            return 1;
        }
        // F2: a float program runs. `check_float_ok` exercises float parameters,
        // returns, locals, conversions and arithmetic; its `main` returns Int.
        if (!run_stdio_case("run-float-ok", {"curlee", "run", rel_float_ok.string()},
                            dir / "run_float_ok.stdout.golden",
                            dir / "run_float_ok.stderr.golden", true))
        {
            return 1;
        }
        // F2: the computed value is observable — `main` returns an F64
        // expression, so `curlee run` prints `result 4.249`.
        if (!run_stdio_case("run-float-value",
                            {"curlee", "run", rel_run_float_value.string()},
                            dir / "run_float_value.stdout.golden",
                            dir / "run_float_value.stderr.golden", true))
        {
            return 1;
        }
        // Issue #310: float array elements execute in the VM — `main`
        // returns an F64 computed from F32/F64 array reads, so `curlee run`
        // prints the computed value (the observable execution proof).
        if (!run_stdio_case("run-float-array-value",
                            {"curlee", "run",
                             rel_run_float_array_value.string()},
                            dir / "run_float_array_value.stdout.golden",
                            dir / "run_float_array_value.stderr.golden", true))
        {
            return 1;
        }
        // F2: a float program emits freestanding C on x86_64 (the golden pins
        // `float`/`double`, the `f`-suffixed F32 literal and the C casts).
        if (!run_stdio_case("build-float-value",
                            {"curlee", "build", "--target", "freestanding-c", "-o", "-",
                             rel_run_float_value.string()},
                            dir / "build_float_value.stdout.golden",
                            dir / "build_float_value.stderr.golden", true))
        {
            return 1;
        }
        if (!run_stdio_case("build-float-local",
                            {"curlee", "build", "--target", "freestanding-c", "-o", "-",
                             rel_build_float_local.string()},
                            dir / "build_float_local.stdout.golden",
                            dir / "build_float_local.stderr.golden", true))
        {
            return 1;
        }
        // F2: the i386 freestanding target rejects F32/F64 with the reasoned,
        // span-precise §5.5 diagnostic (SSE disabled + x87 excess precision;
        // no soft-float helpers in runtime/libgcc32_helpers.c).
        if (!run_stderr_case("build-float-i386-not-supported",
                             {"curlee", "build", "--target", "freestanding-c", "--arch", "i386",
                              "-o", "/dev/null", rel_build_float_local.string()},
                             dir / "build_float_i386_not_supported.stderr.golden", false))
        {
            return 1;
        }
        // Issue #314: the x86_64 `--link` kernel target enables SSE on the
        // boot path (crt0.S sets CR4.OSFXSR) and compiles with SSE2 plus
        // -ffp-contract=off, so float kernels build and agree with the VM.
        // The i386 rejection above is unchanged; the removed
        // build_float_link_not_supported golden pinned the old fail-closed
        // behavior, now replaced by the float-kernel qemu boot step in
        // scripts/freestanding_ci.sh.
        if (!run_stderr_case("check-float-reject-ops",
                             {"curlee", "check", rel_float_reject_ops.string()},
                             dir / "check_float_reject_ops.golden", false))
        {
            return 1;
        }
        if (!run_stderr_case("check-float-reject-contract",
                             {"curlee", "check", rel_float_reject_contract.string()},
                             dir / "check_float_reject_contract.golden", false))
        {
            return 1;
        }
        if (!run_stderr_case("check-float-reject-function-contract",
                             {"curlee", "check", rel_float_reject_function_contract.string()},
                             dir / "check_float_reject_function_contract.golden", false))
        {
            return 1;
        }
        if (!run_stderr_case("check-float-reject-bool-position",
                             {"curlee", "check", rel_float_reject_bool_position.string()},
                             dir / "check_float_reject_bool_position.golden", false))
        {
            return 1;
        }
        if (!run_stderr_case("check-float-reject-refinement",
                             {"curlee", "check", rel_float_reject_refinement.string()},
                             dir / "check_float_reject_refinement.golden", false))
        {
            return 1;
        }
        if (!run_stderr_case("check-float-reject-ghost",
                             {"curlee", "check", rel_float_reject_ghost.string()},
                             dir / "check_float_reject_ghost.golden", false))
        {
            return 1;
        }

        // Regression (issue #305 review): a float-bearing signature is still
        // REGISTERED with the verifier (only its clauses are rejected), so the
        // body is lowered and obligations that do not depend on a float value
        // are still checked. All three cases below were silently accepted (rc 0,
        // no output) before the fix.
        if (!run_stderr_case("check-float-body-bounds",
                             {"curlee", "check", rel_float_body_bounds.string()},
                             dir / "check_float_body_bounds.golden", false))
        {
            return 1;
        }
        if (!run_stderr_case("check-float-body-call-requires",
                             {"curlee", "check", rel_float_body_call_requires.string()},
                             dir / "check_float_body_call_requires.golden", false))
        {
            return 1;
        }
        if (!run_stderr_case("check-float-main-bounds",
                             {"curlee", "check", rel_float_main_bounds.string()},
                             dir / "check_float_main_bounds.golden", false))
        {
            return 1;
        }
        // No implicit numeric conversion between the float widths: an F64 value
        // cannot initialize an F32 binding (or vice versa) — f32()/f64() are
        // required. This replaces the former renderer-only
        // tests/diagnostics/float_implicit_conversion case, which only exercised
        // the diagnostic renderer on a synthetic message and never lexed,
        // parsed or type-checked a float.
        if (!run_stderr_case("check-float-implicit-conversion",
                             {"curlee", "check", rel_float_implicit_conversion.string()},
                             dir / "check_float_implicit_conversion.golden", false))
        {
            return 1;
        }
        // A float value referenced from a predicate (or refined) in a
        // float-bearing function fails closed with an explicit float diagnostic,
        // not an incidental "unknown predicate name". This program was silently
        // accepted before the fix.
        if (!run_stderr_case("check-float-predicate",
                             {"curlee", "check", rel_float_predicate.string()},
                             dir / "check_float_predicate.golden", false))
        {
            return 1;
        }

        // Regression (issue #305 F1 review, blockers 1 and 2). Blocker 1: the
        // float-typed `let`/assignment paths used to return without lowering
        // (or even walking) the initializer/RHS, dropping array-bounds
        // obligations. Blocker 2: check_call used to return on a
        // float-signature (and non-Int/Bool-parameter) callee before lowering
        // arguments. All of these programs were accepted silently (rc 0) before
        // the fix.
        if (!run_stderr_case("check-float-let-index-bounds",
                             {"curlee", "check", rel_float_let_index_bounds.string()},
                             dir / "check_float_let_index_bounds.golden", false))
        {
            return 1;
        }
        if (!run_stderr_case("check-float-let-index-bounds-float-fn",
                             {"curlee", "check", rel_float_let_index_bounds_float_fn.string()},
                             dir / "check_float_let_index_bounds_float_fn.golden", false))
        {
            return 1;
        }
        if (!run_stderr_case("check-float-assign-index-bounds",
                             {"curlee", "check", rel_float_assign_index_bounds.string()},
                             dir / "check_float_assign_index_bounds.golden", false))
        {
            return 1;
        }
        if (!run_stderr_case("check-float-callee-arg-bounds",
                             {"curlee", "check", rel_float_callee_arg_bounds.string()},
                             dir / "check_float_callee_arg_bounds.golden", false))
        {
            return 1;
        }
        if (!run_stderr_case("check-float-callee-arg-assign-bounds",
                             {"curlee", "check", rel_float_callee_arg_assign_bounds.string()},
                             dir / "check_float_callee_arg_assign_bounds.golden", false))
        {
            return 1;
        }
        if (!run_stderr_case("check-float-callee-int-let-arg-bounds",
                             {"curlee", "check", rel_float_callee_int_let_arg_bounds.string()},
                             dir / "check_float_callee_int_let_arg_bounds.golden", false))
        {
            return 1;
        }
        // -------------------------------------------------------------------
        // Issue #305 phase F3 — floating-point contract verification.
        // -------------------------------------------------------------------
        // The §6 linear contract verifies end to end (rc 0, no output): the
        // acceptance criterion 2 fixture.
        if (!run_stderr_case("check-float-contract-linear",
                             {"curlee", "check", rel_float_contract_linear.string()},
                             dir / "check_float_contract_linear.golden", true))
        {
            return 1;
        }
        // A symbolic float product (the weight x state shape) is out of
        // fragment: a span-precise hard error, never an approximation.
        if (!run_stderr_case("check-float-reject-nonlinear-product",
                             {"curlee", "check", rel_float_reject_nonlinear_product.string()},
                             dir / "check_float_reject_nonlinear_product.golden", false))
        {
            return 1;
        }
        // Equality on a computed float has no margin argument.
        if (!run_stderr_case("check-float-reject-computed-equality",
                             {"curlee", "check", rel_float_reject_computed_equality.string()},
                             dir / "check_float_reject_computed_equality.golden", false))
        {
            return 1;
        }
        // Issue #309 opt-in exact path: the same computed-float equality
        // fixture verifies with `CURLEE_VERIFY_FP=1` (exact obligation, no
        // hard error). The guard restores the environment afterwards so the
        // remaining default-path cases stay byte-for-byte identical.
        {
            EnvVarGuard fp_exact_guard("CURLEE_VERIFY_FP");
            ::setenv("CURLEE_VERIFY_FP", "1", 1);
            if (!run_stderr_case("check-float-exact-fp-optin",
                                 {"curlee", "check",
                                  rel_float_reject_computed_equality.string()},
                                 dir / "check_float_exact_fp_optin.golden",
                                 true))
            {
                return 1;
            }
            // The negated exact obligation (`!=` on a computed float)
            // verifies under the same opt-in: the `!exact` arm discharges
            // instead of erroring.
            if (!run_stderr_case("check-float-exact-fp-optin-neq",
                                 {"curlee", "check",
                                  rel_float_computed_inequality.string()},
                                 dir / "check_float_exact_fp_optin_neq.golden",
                                 true))
            {
                return 1;
            }
        }
        // A divisor with no positive floor: a verification failure carrying the
        // floor, magnitude and ensures diagnostics for the same call.
        if (!run_stderr_case("check-float-div-no-floor",
                             {"curlee", "check", rel_float_div_no_floor.string()},
                             dir / "check_float_div_no_floor.golden", false))
        {
            return 1;
        }
        // The B2 branch-fact counterexample: must NOT discharge (a float
        // condition assumes the margin-carrying fact, never the exact relation).
        if (!run_stderr_case("check-float-cond-branch-fact",
                             {"curlee", "check", rel_float_cond_branch_fact.string()},
                             dir / "check_float_cond_branch_fact.golden", false))
        {
            return 1;
        }
        // The two executed false proofs: a strict `>`/`<` clause must FAIL for
        // equal operands, and the else branch of `if (a > b)` must not prove an
        // impossible clause.
        if (!run_stderr_case("check-float-strict-prove-gt",
                             {"curlee", "check", rel_float_strict_prove_gt.string()},
                             dir / "check_float_strict_prove_gt.golden", false))
        {
            return 1;
        }
        if (!run_stderr_case("check-float-strict-prove-lt",
                             {"curlee", "check", rel_float_strict_prove_lt.string()},
                             dir / "check_float_strict_prove_lt.golden", false))
        {
            return 1;
        }
        if (!run_stderr_case("check-float-else-leak",
                             {"curlee", "check", rel_float_else_leak.string()},
                             dir / "check_float_else_leak.golden", false))
        {
            return 1;
        }
        if (!run_stderr_case("check-float-while-deny",
                             {"curlee", "check", rel_float_while_deny.string()},
                             dir / "check_float_while_deny.golden", false))
        {
            return 1;
        }
        // Positive controls: the strictness correction must not reject a
        // legitimately provable strict clause, and must not weaken (or change
        // the acceptance of) the non-strict `>=`/`<=` fragment.
        if (!run_stderr_case("check-float-strict-margin-ok",
                             {"curlee", "check", rel_float_strict_margin_ok.string()},
                             dir / "check_float_strict_margin_ok.golden", true))
        {
            return 1;
        }
        if (!run_stderr_case("check-float-nonstrict-margin-ok",
                             {"curlee", "check", rel_float_nonstrict_margin_ok.string()},
                             dir / "check_float_nonstrict_margin_ok.golden", true))
        {
            return 1;
        }
        // Buffered divisor floor in an Int-returning function: must now FAIL.
        if (!run_stderr_case("check-float-div-floor-buffered",
                             {"curlee", "check", rel_float_div_floor_buffered.string()},
                             dir / "check_float_div_floor_buffered.golden", false))
        {
            return 1;
        }
        // Issue #305 phase F3 negation-role fix: `prove(!A)` must be
        // `!assume(A)`, not `deny(A)`. The reproducer and the four-operator x
        // both-orientation boundary families were all accepted (rc 0, no output)
        // before the fix; they must now FAIL. Each `boundary_*` fixture holds
        // four functions covering `>`, `>=`, `<`, `<=` with the boundary pair in
        // both operand orientations.
        if (!run_stderr_case("check-float-neg-clause-repro",
                             {"curlee", "check", rel_float_neg_clause_repro.string()},
                             dir / "check_float_neg_clause_repro.golden", false))
        {
            return 1;
        }
        if (!run_stderr_case("check-float-neg-clause-boundary-mid1",
                             {"curlee", "check", rel_float_neg_clause_boundary_mid1.string()},
                             dir / "check_float_neg_clause_boundary_mid1.golden", false))
        {
            return 1;
        }
        if (!run_stderr_case("check-float-neg-clause-boundary-mid100",
                             {"curlee", "check", rel_float_neg_clause_boundary_mid100.string()},
                             dir / "check_float_neg_clause_boundary_mid100.golden", false))
        {
            return 1;
        }
        // Positive control: a true negated clause, negations over `>=`/`<=`,
        // and the unchanged non-negated `&&`/`||` fragment all still verify.
        if (!run_stderr_case("check-float-neg-clause-ok",
                             {"curlee", "check", rel_float_neg_clause_ok.string()},
                             dir / "check_float_neg_clause_ok.golden", true))
        {
            return 1;
        }
        // Issue #305 phase F3 loop-carried soundness blocker: the false
        // postcondition must be rejected, and the positive controls must still
        // verify (no blanket rejection of float loops / branch joins).
        if (!run_stderr_case("check-float-loop-poststate",
                             {"curlee", "check", rel_float_loop_poststate.string()},
                             dir / "check_float_loop_poststate.golden", false))
        {
            return 1;
        }
        if (!run_stderr_case("check-float-loop-ok",
                             {"curlee", "check", rel_float_loop_ok.string()},
                             dir / "check_float_loop_ok.golden", true))
        {
            return 1;
        }

        // No floats involved: a non-Int/Bool (U8) parameter callee used to skip
        // argument lowering entirely, dropping the same bounds obligation. The
        // blocker-2 restructure (lower arguments before every early return)
        // covers this case too.
        if (!run_stderr_case("check-unsigned-callee-arg-bounds",
                             {"curlee", "check", rel_unsigned_callee_arg_bounds.string()},
                             dir / "check_unsigned_callee_arg_bounds.golden", false))
        {
            return 1;
        }

        // Regression (issue #305 F1 follow-up FU-1): the `unsafe` body is walked
        // for expression ids, so a float binding plus Phys read/write inside
        // `unsafe` type-checks and verifies cleanly (the twin outside `unsafe`
        // behaves identically).
        if (!run_stderr_case("check-float-unsafe-phys",
                             {"curlee", "check", rel_float_unsafe_phys.string()},
                             dir / "check_float_unsafe_phys.golden", true))
        {
            return 1;
        }

        // Regression (issue #305 F1 follow-up FU-2). Accepted: a direct,
        // clause-free float-signature call initializer/RHS (unconstrained
        // binding is sound). Rejected: the same call nested in a larger
        // expression, or a callee that mixes a modelled (Int) parameter with its
        // float one.
        if (!run_stderr_case("check-float-signature-call-direct",
                             {"curlee", "check", rel_float_signature_call_direct.string()},
                             dir / "check_float_signature_call_direct.golden", true))
        {
            return 1;
        }
        if (!run_stderr_case("check-float-signature-call-assign-direct",
                             {"curlee", "check", rel_float_signature_call_assign_direct.string()},
                             dir / "check_float_signature_call_assign_direct.golden", true))
        {
            return 1;
        }
        if (!run_stderr_case("check-float-signature-call-compound",
                             {"curlee", "check", rel_float_signature_call_compound.string()},
                             dir / "check_float_signature_call_compound.golden", false))
        {
            return 1;
        }
        if (!run_stderr_case("check-float-signature-call-mixed",
                             {"curlee", "check", rel_float_signature_call_mixed.string()},
                             dir / "check_float_signature_call_mixed.golden", false))
        {
            return 1;
        }
        if (!run_stderr_case("check-float-signature-call-assign",
                             {"curlee", "check", rel_float_signature_call_assign.string()},
                             dir / "check_float_signature_call_assign.golden", false))
        {
            return 1;
        }
    }
    catch (const std::exception& e)
    {
        std::cerr << "exception: " << e.what() << "\n";
        return 2;
    }

    std::cout << "OK\n";
    return 0;
}
