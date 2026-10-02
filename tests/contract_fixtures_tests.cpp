// SPDX-License-Identifier: LicenseRef-Capsize-Proprietary
//
// Runs every `tests/contracts/**/*.curlee` fixture through `curlee check`
// and compares the outcome with the directives in the file's leading
// comment lines:
//
//   // expect: pass            the program must check cleanly
//   // expect: fail            the program must be rejected
//   // error: <text>           stderr must contain <text> (repeatable)
//   // flags: <args>           extra `check` arguments, e.g. --strict-loops
//   // run: <text>             `curlee run` stdout must contain <text>
//                              (repeatable; the program is run only for
//                              `expect: pass` fixtures)
//   // parse: <text>           `curlee parse` stdout must contain <text>
//                              (repeatable; for `expect: pass` fixtures)
//   // run-error: <text>       `curlee run` must fail with <text> on stderr
//                              (repeatable; for `expect: pass` fixtures)
//
// A fixture that names no `expect:` directive is an error, so a typo cannot
// turn a rejection test into a silent pass.
#include <algorithm>
#include <curlee/cli/cli.h>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

namespace fs = std::filesystem;

namespace
{

struct Fixture
{
    fs::path path;
    std::string expect;
    std::vector<std::string> errors;
    std::vector<std::string> flags;
    std::vector<std::string> run_output;
    std::vector<std::string> parse_output;
    std::vector<std::string> run_errors;
};

struct Captured
{
    int rc = 0;
    std::string out;
    std::string err;
};

Captured run_cli(std::vector<std::string> args)
{
    std::ostringstream out;
    std::ostringstream err;
    auto* old_out = std::cout.rdbuf(out.rdbuf());
    auto* old_err = std::cerr.rdbuf(err.rdbuf());
    std::vector<char*> argv;
    for (auto& a : args)
    {
        argv.push_back(a.data());
    }
    const int rc =
        curlee::cli::run(static_cast<int>(argv.size()), argv.data());
    std::cout.rdbuf(old_out);
    std::cerr.rdbuf(old_err);
    return Captured{rc, out.str(), err.str()};
}

std::string after(const std::string& line, const std::string& key)
{
    if (line.rfind(key, 0) != 0)
    {
        return {};
    }
    auto value = line.substr(key.size());
    const auto first = value.find_first_not_of(' ');
    return first == std::string::npos ? std::string{} : value.substr(first);
}

std::vector<std::string> split_words(const std::string& text)
{
    std::vector<std::string> words;
    std::istringstream stream(text);
    for (std::string w; stream >> w;)
    {
        words.push_back(w);
    }
    return words;
}

void read_setting(const std::string& line, Fixture& fx)
{
    if (auto value = after(line, "// expect:"); !value.empty())
    {
        fx.expect = value;
    }
    if (auto value = after(line, "// flags:"); !value.empty())
    {
        fx.flags = split_words(value);
    }
}

void read_directive(const std::string& line, Fixture& fx)
{
    const struct
    {
        const char* key;
        std::vector<std::string>* into;
    } lists[] = {{"// error:", &fx.errors},
                 {"// run:", &fx.run_output},
                 {"// parse:", &fx.parse_output},
                 {"// run-error:", &fx.run_errors}};
    for (const auto& entry : lists)
    {
        if (auto value = after(line, entry.key); !value.empty())
        {
            entry.into->push_back(value);
        }
    }
    read_setting(line, fx);
}

Fixture read_fixture(const fs::path& path)
{
    Fixture fx;
    fx.path = path;
    std::ifstream in(path);
    for (std::string line; std::getline(in, line);)
    {
        read_directive(line, fx);
    }
    return fx;
}

bool contains(const std::string& text, const std::string& needle)
{
    return text.find(needle) != std::string::npos;
}

bool fail(const Fixture& fx, const std::string& why, const std::string& text)
{
    std::cerr << "FAIL " << fx.path.string() << ": " << why << "\n"
              << text << "\n";
    return false;
}

bool check_errors(const Fixture& fx, const Captured& got)
{
    for (const auto& want : fx.errors)
    {
        if (!contains(got.err, want))
        {
            return fail(fx, "stderr lacks '" + want + "'", got.err);
        }
    }
    return true;
}

bool check_run(const Fixture& fx)
{
    if (fx.run_output.empty())
    {
        return true;
    }
    const auto ran = run_cli({"curlee", "run", fx.path.string()});
    for (const auto& want : fx.run_output)
    {
        if (ran.rc != 0 || !contains(ran.out, want))
        {
            return fail(fx, "run output lacks '" + want + "'",
                        ran.out + ran.err);
        }
    }
    return true;
}

bool check_run_errors(const Fixture& fx)
{
    if (fx.run_errors.empty())
    {
        return true;
    }
    const auto ran = run_cli({"curlee", "run", fx.path.string()});
    for (const auto& want : fx.run_errors)
    {
        if (ran.rc == 0 || !contains(ran.err, want))
        {
            return fail(fx, "run error lacks '" + want + "'",
                        ran.out + ran.err);
        }
    }
    return true;
}

bool check_parse(const Fixture& fx)
{
    if (fx.parse_output.empty())
    {
        return true;
    }
    const auto parsed = run_cli({"curlee", "parse", fx.path.string()});
    for (const auto& want : fx.parse_output)
    {
        if (parsed.rc != 0 || !contains(parsed.out, want))
        {
            return fail(fx, "parse output lacks '" + want + "'",
                        parsed.out + parsed.err);
        }
    }
    return true;
}

bool run_fixture(const Fixture& fx)
{
    if (fx.expect != "pass" && fx.expect != "fail")
    {
        return fail(fx, "missing or unknown '// expect:' directive", "");
    }
    std::vector<std::string> args{"curlee", "check"};
    args.insert(args.end(), fx.flags.begin(), fx.flags.end());
    args.push_back(fx.path.string());
    const auto got = run_cli(args);
    if ((got.rc == 0) != (fx.expect == "pass"))
    {
        return fail(fx, "expected " + fx.expect, got.err);
    }
    return check_errors(fx, got) &&
           (fx.expect == "fail" ||
            (check_run(fx) && check_run_errors(fx) && check_parse(fx)));
}

std::vector<fs::path> fixture_paths()
{
    std::vector<fs::path> paths;
    for (const auto& entry :
         fs::recursive_directory_iterator(CURLEE_TEST_CONTRACTS_DIR))
    {
        if (entry.path().extension() == ".curlee")
        {
            paths.push_back(entry.path());
        }
    }
    std::sort(paths.begin(), paths.end());
    return paths;
}

} // namespace

int main()
{
    const auto paths = fixture_paths();
    int failed = 0;
    for (const auto& path : paths)
    {
        failed += run_fixture(read_fixture(path)) ? 0 : 1;
    }
    std::cout << paths.size() << " fixtures, " << failed << " failed\n";
    return failed == 0 && !paths.empty() ? 0 : 1;
}
