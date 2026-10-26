// SPDX-License-Identifier: LicenseRef-Capsize-Proprietary
//
// Gap tests for src/resolver/ingest.cpp. Every case drives the public
// apply_ingest entry with a forged AST: the parser rejects these shapes
// before the resolver ever sees them, so only a direct unit test can
// execute the defensive scalar-type arm and the OS-error arm.

#include <curlee/parser/ast.h>
#include <curlee/resolver/ingest.h>
#include <curlee/source/source_file.h>
#include <filesystem>
#include <iostream>
#include <string>
#include <unistd.h>
#include <vector>

namespace fs = std::filesystem;

namespace
{

int g_failures = 0;

void expect(bool cond, const std::string& what)
{
    if (!cond)
    {
        std::cerr << "FAIL: " << what << "\n";
        ++g_failures;
    }
}

struct TempDir
{
    fs::path path;
    TempDir()
    {
        path = fs::temp_directory_path() /
               ("ingest_gap_" + std::to_string(::getpid()));
        std::error_code ec;
        fs::remove_all(path, ec);
        fs::create_directories(path, ec);
    }
    ~TempDir()
    {
        std::error_code ec;
        fs::remove_all(path, ec);
    }
};

curlee::parser::StaticVarDecl make_decl(const char* type_name,
                                        const char* array_len,
                                        const std::string& ingest_path)
{
    curlee::parser::StaticVarDecl decl;
    decl.name = "gap_static";
    decl.type.name = type_name;
    if (array_len != nullptr)
    {
        decl.type.array_len = std::string(array_len);
    }
    curlee::parser::ArrayLiteralExpr arr;
    auto placeholder = std::make_unique<curlee::parser::Expr>();
    placeholder->node = curlee::parser::IntExpr{.lexeme = "0"};
    arr.value = std::move(placeholder);
    arr.is_ingest = true;
    arr.ingest_path = ingest_path;
    decl.value.node = std::move(arr);
    return decl;
}

std::optional<curlee::diag::Diagnostic>
run_apply(curlee::parser::StaticVarDecl decl, const std::string& src_path)
{
    curlee::parser::Program program;
    program.statics.push_back(std::move(decl));
    curlee::source::SourceFile source{.path = src_path, .contents = ""};
    return curlee::resolver::apply_ingest(program, source);
}

void case_scalar_ingest()
{
    // Scalar static with an ingest initializer: the parser rejects
    // this, so the resolver scalar-type guard is the backstop.
    auto err = run_apply(make_decl("u64", nullptr, "x.npy"),
                         "gap/main.curlee");
    expect(err.has_value(), "scalar ingest must fail");
    expect(err.has_value() &&
               err->message ==
                   "ingest is only allowed as a module-level static "
                   "array initializer",
           "scalar ingest message");
}

void case_overlong_name()
{
    // A 300-byte final component exceeds NAME_MAX, so resolving it
    // fails with ENAMETOOLONG (ingest.cpp:318). The "1_2" length also
    // exercises the underscore-skipping arm (ingest.cpp:83).
    TempDir dir;
    const std::string long_name = std::string(300, 'a') + ".npy";
    auto err = run_apply(make_decl("u8", "1_2", long_name),
                         (dir.path / "main.curlee").string());
    expect(err.has_value(), "overlong ingest path must fail");
    expect(err.has_value() &&
               err->message == "ingest: cannot resolve '" + long_name + "'",
           "overlong ingest path message");
}

void case_unsafe_paths()
{
    const std::vector<std::string> unsafe = {"~x", "$x", "a:b", "a\\b",
                                             ""};
    for (const auto& path : unsafe)
    {
        // Rejected lexically, before any filesystem call.
        auto err = run_apply(make_decl("u8", "1", path),
                             "gap/main.curlee");
        expect(err.has_value(), "unsafe path '" + path + "' must fail");
        expect(err.has_value() &&
                   err->message ==
                       "ingest path must be relative and must not "
                       "contain '..'",
               "unsafe path '" + path + "' message");
    }
}

void case_del_byte()
{
    // DEL takes the second control-byte arm.
    auto err = run_apply(make_decl("u8", "1", "a\x7f"
                                                  "b"),
                         "gap/main.curlee");
    expect(err.has_value(), "DEL path must fail");
    expect(err.has_value() &&
               err->message ==
                   "ingest path must not contain control characters",
           "DEL path message");
}

void case_overlong_length()
{
    // Overlong digit strings are not valid lengths.
    auto err = run_apply(make_decl("u8", "99999999999999999999", "x.npy"),
                         "gap/main.curlee");
    expect(err.has_value(), "overlong length must fail");
    expect(err.has_value() &&
               err->message ==
                   "ingest: invalid declared array length "
                   "'99999999999999999999'",
           "overlong length message");
}

void case_empty_digits()
{
    // Underscores alone leave no digits.
    auto err = run_apply(make_decl("u8", "___", "x.npy"),
                         "gap/main.curlee");
    expect(err.has_value(), "empty digits must fail");
    expect(err.has_value() &&
               err->message ==
                   "ingest: invalid declared array length '___'",
           "empty digits message");
}

void case_dot_dir()
{
    // "." resolves to the declaring directory itself, so the
    // containment check compares a path with itself, then the open
    // rejects the directory.
    TempDir dir;
    auto err = run_apply(make_decl("u8", "1", "."),
                         (dir.path / "main.curlee").string());
    expect(err.has_value(), "dot path must fail");
    expect(err.has_value() &&
               err->message ==
                   "ingest: cannot open '.' (not a regular file)",
           "dot path message");
}

} // namespace

int main()
{
    case_scalar_ingest();
    case_overlong_name();
    case_unsafe_paths();
    case_del_byte();
    case_overlong_length();
    case_empty_digits();
    case_dot_dir();

    if (g_failures != 0)
    {
        return 1;
    }
    std::cout << "ingest_gap_tests: all passed\n";
    return 0;
}
