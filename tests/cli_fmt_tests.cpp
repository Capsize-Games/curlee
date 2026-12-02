// SPDX-License-Identifier: Apache-2.0
// `curlee fmt` formats Curlee sources via lex -> parse -> AST dump
// (issue #383). The canonical dump is idempotent and re-parseable, so
// formatting twice is a no-op and malformed input is a parse diagnostic:
// the command never shells out to `clang-format` or `system()`.
#include <curlee/cli/cli.h>
#include <curlee/lexer/lexer.h>
#include <curlee/parser/parser.h>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

namespace fs = std::filesystem;

[[noreturn]] static void fail(const std::string& msg)
{
    std::cerr << "FAIL: " << msg << "\n";
    std::exit(1);
}

static std::string read_file(const fs::path& path)
{
    std::ifstream in(path, std::ios::binary);
    if (!in)
    {
        fail("failed to open file: " + path.string());
    }
    std::ostringstream buffer;
    buffer << in.rdbuf();
    return buffer.str();
}

static void write_file(const fs::path& path, const std::string& contents)
{
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out)
    {
        fail("failed to write file: " + path.string());
    }
    out << contents;
}

static fs::path find_repo_relative(const fs::path& relative)
{
    fs::path dir = fs::current_path();
    for (int i = 0; i < 8; ++i)
    {
        const fs::path candidate = dir / relative;
        if (fs::exists(candidate))
        {
            return candidate;
        }
        if (!dir.has_parent_path())
        {
            break;
        }
        dir = dir.parent_path();
    }
    fail("unable to locate repo-relative path: " + relative.string());
}

struct RunResult
{
    int rc = 0;
    std::string out;
    std::string err;
};

static RunResult run_cli(std::vector<std::string> argv_storage)
{
    std::ostringstream captured_out;
    std::ostringstream captured_err;
    auto* old_out = std::cout.rdbuf(captured_out.rdbuf());
    auto* old_err = std::cerr.rdbuf(captured_err.rdbuf());

    std::vector<char*> argv;
    argv.reserve(argv_storage.size());
    for (auto& s : argv_storage)
    {
        argv.push_back(s.data());
    }

    RunResult result;
    result.rc = curlee::cli::run(static_cast<int>(argv.size()), argv.data());
    result.out = captured_out.str();
    result.err = captured_err.str();

    std::cout.rdbuf(old_out);
    std::cerr.rdbuf(old_err);
    return result;
}

// Parse `src` and dump it. `what` names the input for diagnostics.
static std::string dump_source(const std::string& src, const std::string& what)
{
    const auto lexed = curlee::lexer::lex(src);
    if (!std::holds_alternative<std::vector<curlee::lexer::Token>>(lexed))
    {
        fail("lex failed on " + what);
    }
    const auto& tokens = std::get<std::vector<curlee::lexer::Token>>(lexed);
    const auto parsed = curlee::parser::parse(tokens);
    if (!std::holds_alternative<curlee::parser::Program>(parsed))
    {
        fail("parse failed on " + what);
    }
    return curlee::parser::dump(std::get<curlee::parser::Program>(parsed));
}

// The round-trip contract (issue #383): dumping, re-parsing, and dumping
// again must fixpoint, so `parse(fmt(x))` renders exactly like `parse(x)`.
static void check_fixpoint(const std::string& src, const std::string& what)
{
    const std::string once = dump_source(src, what);
    const std::string twice = dump_source(once, what + " (redump)");
    if (once != twice)
    {
        fail("dump is not a fixpoint for " + what + ":\n--- once:\n" + once +
             "\n--- twice:\n" + twice);
    }
}

// The CLI result for a formattable file: canonical dump plus one trailing
// newline (empty programs stay empty).
static std::string canonical_text(const std::string& src,
                                  const std::string& what)
{
    std::string formatted = dump_source(src, what);
    if (!formatted.empty() && formatted.back() != '\n')
    {
        formatted += '\n';
    }
    return formatted;
}

static void check_canonical_spelling()
{
    // Operators spell symbolically (`+`, `==`, ...) so the output
    // re-parses: the diagnostic word forms (`plus`, ...) do not lex as
    // operators. Redundant group parens collapse so nesting cannot grow
    // one pair per round-trip (`(a + b)` stays `(a + b)`).
    check_fixpoint("fn f(x: Int) -> Int { return (x + 1); }\n",
                   "grouped binary expr");
    check_fixpoint("fn f(x: Int) -> Int { return ((x + 1)); }\n",
                   "doubly grouped binary expr");
    check_fixpoint("fn f(x: Int) -> Int { return (x); }\n",
                   "grouped name expr");
    check_fixpoint("fn f(x: Int) -> Int { return -x; }\n", "unary expr");
    check_fixpoint("fn f(x: Int) -> Int { return !true; }\n",
                   "bang unary expr");
    check_fixpoint("fn f(x: Int) -> Int [ requires ((result == x));\n"
                   "  ensures (ok); ] { return x; }\n",
                   "grouped predicates");
}

static void check_golden_happy(const fs::path& temp_dir)
{
    // Happy: an unformatted file formats to the golden canonical text.
    const fs::path basic_path = temp_dir / "basic.curlee";
    write_file(basic_path,
               read_file(find_repo_relative(fs::path("tests") / "cli_fmt" /
                                            "basic.curlee")));
    const RunResult run = run_cli({"curlee", "fmt", basic_path.string()});
    if (run.rc != 0)
    {
        fail("expected fmt to succeed: " + run.err);
    }
    const std::string expected =
        read_file(find_repo_relative(fs::path("tests") / "cli_fmt" /
                                     "basic.expected.curlee"));
    if (read_file(basic_path) != expected)
    {
        fail("formatted output did not match the golden file");
    }
}

static void check_sad_idempotent(const fs::path& temp_dir)
{
    // Sad: formatting the golden file is a no-op, and --check passes.
    const fs::path formatted_path = temp_dir / "formatted.curlee";
    const std::string expected =
        read_file(find_repo_relative(fs::path("tests") / "cli_fmt" /
                                     "basic.expected.curlee"));
    write_file(formatted_path, expected);
    const RunResult run = run_cli({"curlee", "fmt", formatted_path.string()});
    if (run.rc != 0)
    {
        fail("expected fmt to succeed for already-formatted file");
    }
    if (read_file(formatted_path) != expected)
    {
        fail("expected fmt to be idempotent for already-formatted file");
    }
    const RunResult check =
        run_cli({"curlee", "fmt", "--check", formatted_path.string()});
    if (check.rc != 0)
    {
        fail("expected fmt --check to pass on formatted file: " + check.err);
    }
}

static void check_check_mode(const fs::path& temp_dir)
{
    // Sad: --check fails on an unformatted file; formatting then passes.
    const fs::path unformatted_path = temp_dir / "unformatted.curlee";
    const std::string src = "fn  main()  ->  Int  {  return  0;  }\n";
    write_file(unformatted_path, src);
    const RunResult before =
        run_cli({"curlee", "fmt", "--check", unformatted_path.string()});
    if (before.rc == 0)
    {
        fail("expected fmt --check to fail on unformatted file");
    }
    if (before.err.find("not formatted") == std::string::npos)
    {
        fail("expected fmt --check to report the file: " + before.err);
    }
    const RunResult fmt =
        run_cli({"curlee", "fmt", unformatted_path.string()});
    if (fmt.rc != 0)
    {
        fail("expected fmt to succeed: " + fmt.err);
    }
    if (read_file(unformatted_path) != canonical_text(src, "unformatted"))
    {
        fail("fmt output did not match the canonical dump");
    }
    const RunResult after =
        run_cli({"curlee", "fmt", "--check", unformatted_path.string()});
    if (after.rc != 0)
    {
        fail("expected fmt --check to pass after formatting: " + after.err);
    }
}

static void check_vacuous_inputs(const fs::path& temp_dir)
{
    // Sad: empty and import-only files are already canonical.
    const fs::path empty_path = temp_dir / "empty.curlee";
    write_file(empty_path, "");
    const RunResult empty_run =
        run_cli({"curlee", "fmt", empty_path.string()});
    if (empty_run.rc != 0)
    {
        fail("expected fmt to succeed on an empty file: " + empty_run.err);
    }
    if (!read_file(empty_path).empty())
    {
        fail("expected fmt to leave an empty file empty");
    }
    const fs::path import_path = temp_dir / "import_only.curlee";
    write_file(import_path, "import foo;\n");
    const RunResult import_run =
        run_cli({"curlee", "fmt", import_path.string()});
    if (import_run.rc != 0)
    {
        fail("expected fmt to succeed on an import-only file: " +
             import_run.err);
    }
    if (read_file(import_path) != "import foo;\n")
    {
        fail("expected fmt to leave an import-only file unchanged");
    }
}

static void check_malformed(const fs::path& temp_dir)
{
    // Bad: malformed input is a parse diagnostic, not a shell-out failure,
    // and the file is left alone.
    const fs::path malformed_path = temp_dir / "malformed.curlee";
    write_file(malformed_path, "fn broken( {\n");
    const RunResult run = run_cli({"curlee", "fmt", malformed_path.string()});
    if (run.rc == 0)
    {
        fail("expected fmt to fail on malformed input");
    }
    if (run.err.empty())
    {
        fail("expected fmt to report malformed input");
    }
    if (run.err.find("clang-format") != std::string::npos)
    {
        fail("fmt must not mention clang-format: " + run.err);
    }
    if (read_file(malformed_path) != "fn broken( {\n")
    {
        fail("fmt must not rewrite malformed input");
    }
    const RunResult check =
        run_cli({"curlee", "fmt", "--check", malformed_path.string()});
    if (check.rc == 0)
    {
        fail("expected fmt --check to fail on malformed input");
    }
}

static void check_non_curlee_and_lex(const fs::path& temp_dir)
{
    // Bad: C++ sources are not Curlee programs. The old implementation
    // shelled out to clang-format and would have reformatted this file;
    // the real formatter rejects it.
    const fs::path cpp_path = temp_dir / "not_curlee.curlee";
    write_file(cpp_path, "int   main(){return 0;}\n");
    const RunResult cpp_run = run_cli({"curlee", "fmt", cpp_path.string()});
    if (cpp_run.rc == 0)
    {
        fail("expected fmt to fail on non-Curlee input");
    }
    if (read_file(cpp_path) != "int   main(){return 0;}\n")
    {
        fail("fmt must not rewrite non-Curlee input");
    }
    // Bad: invalid characters are lex diagnostics.
    const fs::path lex_path = temp_dir / "lex_error.curlee";
    write_file(lex_path, "fn f() -> Int { return 0; } `\n");
    const RunResult lex_run = run_cli({"curlee", "fmt", lex_path.string()});
    if (lex_run.rc == 0)
    {
        fail("expected fmt to fail on invalid characters");
    }
    if (lex_run.err.find("invalid character") == std::string::npos)
    {
        fail("expected a lex diagnostic: " + lex_run.err);
    }
}

static void check_io_failures(const fs::path& temp_dir)
{
    // Bad: missing files and unwritable targets fail without shelling out.
    const fs::path missing_path = temp_dir / "missing.curlee";
    fs::remove(missing_path);
    const RunResult missing_run =
        run_cli({"curlee", "fmt", missing_path.string()});
    if (missing_run.rc == 0)
    {
        fail("expected fmt to fail for a missing file");
    }
    if (missing_run.err.find("failed to open file") == std::string::npos)
    {
        fail("expected a load diagnostic: " + missing_run.err);
    }
    const fs::path readonly_path = temp_dir / "readonly.curlee";
    write_file(readonly_path, "fn  main()  ->  Int  {  return  0;  }\n");
    fs::permissions(readonly_path,
                    fs::perms::owner_read | fs::perms::group_read |
                        fs::perms::others_read);
    const RunResult readonly_run =
        run_cli({"curlee", "fmt", readonly_path.string()});
    if (readonly_run.rc == 0)
    {
        fail("expected fmt to fail for an unwritable file");
    }
    if (readonly_run.err.find("cannot write file") == std::string::npos)
    {
        fail("expected a write diagnostic: " + readonly_run.err);
    }
    fs::permissions(readonly_path,
                    fs::perms::owner_read | fs::perms::owner_write |
                        fs::perms::group_read | fs::perms::others_read);
}

static void check_corpus_file(const fs::path& source, const fs::path& temp_dir,
                              const std::string& entry)
{
    check_fixpoint(read_file(source), entry);
    const fs::path target = temp_dir / source.filename().concat(".fmt.curlee");
    write_file(target, read_file(source));
    const RunResult run = run_cli({"curlee", "fmt", target.string()});
    if (run.rc != 0)
    {
        fail("expected fmt to succeed on " + entry + ": " + run.err);
    }
    const std::string want = canonical_text(read_file(source), entry);
    if (read_file(target) != want)
    {
        fail("fmt CLI output diverged from the canonical dump for " + entry);
    }
    const RunResult again = run_cli({"curlee", "fmt", target.string()});
    if (again.rc != 0 || read_file(target) != want)
    {
        fail("fmt is not idempotent for " + entry);
    }
}

static void check_corpus(const fs::path& temp_dir)
{
    // Happy: the stdlib + examples corpus round-trips through the dump, and
    // the CLI result matches the canonical text for every corpus file. The
    // linear_* examples stay unparseable by design (see examples_tests).
    const std::vector<std::string> corpus = {
        "stdlib/v1/std/fs.curlee",     "stdlib/v1/std/io.curlee",
        "stdlib/v1/std/math.curlee",   "stdlib/v1/std/rng.curlee",
        "stdlib/v1/std/tty.curlee",    "stdlib/v1/std/vec.curlee",
        "examples/enum_variant_ops.curlee",
        "examples/mvp_run_control_flow.curlee",
        "examples/mvp_run_int.curlee",
        "examples/pilot_budget_gate.curlee",
    };
    for (const std::string& entry : corpus)
    {
        check_corpus_file(find_repo_relative(fs::path(entry)), temp_dir,
                          entry);
    }
}

static void check_run_shorthand()
{
    // Shorthand: `curlee <file.curlee>` behaves like `curlee run`.
    const fs::path run_success =
        fs::path("tests") / "fixtures" / "run_success.curlee";
    const fs::path fixture = find_repo_relative(run_success);
    const RunResult first = run_cli({"curlee", fixture.string()});
    if (first.rc != 0)
    {
        fail("expected shorthand run to succeed");
    }
    if (first.out.find("curlee run: result 3") == std::string::npos)
    {
        fail("expected shorthand run output to include result");
    }
    // Again: exercise the empty_caps() fast path after the local static is
    // initialized.
    const RunResult second = run_cli({"curlee", fixture.string()});
    if (second.rc != 0)
    {
        fail("expected shorthand run to succeed");
    }
    if (second.out.find("curlee run: result 3") == std::string::npos)
    {
        fail("expected shorthand run output to include result");
    }
    // Runnable imports: module-qualified function calls should work.
    const fs::path qualified = find_repo_relative(
        fs::path("tests") / "fixtures" / "qualified_call" / "main.curlee");
    const RunResult run = run_cli({"curlee", "run", qualified.string()});
    if (run.rc != 0)
    {
        fail("expected imported-module run to succeed; stderr: " + run.err);
    }
    if (run.out.find("curlee run: result 42") == std::string::npos)
    {
        fail("expected imported-module run output to include result 42");
    }
}

int main()
{
    const fs::path temp_dir = fs::current_path() / "cli_fmt_tests";
    fs::remove_all(temp_dir);
    fs::create_directories(temp_dir);

    check_canonical_spelling();
    check_golden_happy(temp_dir);
    check_sad_idempotent(temp_dir);
    check_check_mode(temp_dir);
    check_vacuous_inputs(temp_dir);
    check_malformed(temp_dir);
    check_non_curlee_and_lex(temp_dir);
    check_io_failures(temp_dir);
    check_corpus(temp_dir);
    check_run_shorthand();

    fs::remove_all(temp_dir);
    std::cout << "OK\n";
    return 0;
}
