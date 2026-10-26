// SPDX-License-Identifier: LicenseRef-Capsize-Proprietary
//
// Coverage for ingest path validation and header edges: empty and
// bad-character paths, non-array ingest declarations, over-long
// declared lengths, unknown element kinds, malformed fortran_order
// values, and the ambiguous-import hint note.
#include <cstdlib>
#include <curlee/cli/cli.h>
#include <curlee/resolver/module_loader.h>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <string_view>
#include <unistd.h>
#include <vector>

namespace fs = std::filesystem;

namespace
{

int g_failures = 0;

void fail(const std::string& msg)
{
    std::cerr << "FAIL: " << msg << "\n";
    ++g_failures;
}

struct CapturedRun
{
    int rc = 0;
    std::string out;
    std::string err;
};

CapturedRun run_cli(std::vector<std::string> argv_storage)
{
    std::ostringstream captured_out;
    std::ostringstream captured_err;
    std::streambuf* old_out = std::cout.rdbuf(captured_out.rdbuf());
    std::streambuf* old_err = std::cerr.rdbuf(captured_err.rdbuf());

    std::vector<char*> argv;
    argv.reserve(argv_storage.size());
    for (std::string& s : argv_storage)
    {
        argv.push_back(s.data());
    }
    CapturedRun run;
    run.rc =
        curlee::cli::run(static_cast<int>(argv.size()), argv.data());

    std::cout.rdbuf(old_out);
    std::cerr.rdbuf(old_err);
    run.out = captured_out.str();
    run.err = captured_err.str();
    return run;
}

void write_file(const fs::path& path, const std::string& contents)
{
    std::ofstream out(path, std::ios::binary);
    out << contents;
}

// Assemble a minimal valid `[U8; count]` `.npy` blob (v1.0,
// 64-byte-aligned header).
std::string u8_blob(std::size_t count)
{
    const std::string dict =
        "{'descr': '|u1', 'fortran_order': False, 'shape': (" +
        std::to_string(count) + ",), }";
    const std::size_t total = 10 + dict.size() + 1;
    const std::size_t pad = (64 - total % 64) % 64;
    std::string header = dict + std::string(pad, ' ') + "\n";

    std::string out("\x93NUMPY", 6);
    out.push_back('\x01');
    out.push_back('\x00');
    const auto len = static_cast<unsigned>(header.size());
    out.push_back(static_cast<char>(len & 0xFF));
    out.push_back(static_cast<char>((len >> 8) & 0xFF));
    out += header;
    out += std::string(count, '\0');
    return out;
}

// Assemble a `.npy` blob with a caller-supplied header dict (v1.0,
// 64-byte-aligned). Used for malformed-header cases the valid helper
// cannot express.
std::string blob_with_dict(const std::string& dict,
                           std::size_t payload)
{
    const std::size_t total = 10 + dict.size() + 1;
    const std::size_t pad = (64 - total % 64) % 64;
    std::string header = dict + std::string(pad, ' ') + "\n";

    std::string out("\x93NUMPY", 6);
    out.push_back('\x01');
    out.push_back('\x00');
    const auto len = static_cast<unsigned>(header.size());
    out.push_back(static_cast<char>(len & 0xFF));
    out.push_back(static_cast<char>((len >> 8) & 0xFF));
    out += header;
    out += std::string(payload, '\0');
    return out;
}

// Create `dir`, write `dir/check.curlee` referencing `ingest_path`,
// and run `curlee check` on it.
CapturedRun check_ingest(const fs::path& dir,
                         const std::string& ingest_path)
{
    write_file(dir / "check.curlee",
               "// SPDX-License-Identifier: LicenseRef-Capsize-Proprietary\n"
               "static w: [U8; 4] = ingest(\"" +
                   ingest_path + "\");\n");
    return run_cli(
        {"curlee", "check", (dir / "check.curlee").string()});
}

void expect_rejected(const std::string& name,
                     const CapturedRun& run,
                     const std::string& needle)
{
    if (run.rc == 0)
    {
        fail(name + ": expected non-zero exit (no abort, diagnostic)");
        return;
    }
    if (run.err.find(needle) == std::string::npos)
    {
        fail(name + ": expected stderr to contain '" + needle +
             "', got: " + run.err);
    }
}

void test_empty_path()
{
    std::error_code ec;
    const fs::path base =
        fs::temp_directory_path() / "curlee_ingest_empty_case";
    fs::remove_all(base, ec);
    fs::create_directories(base, ec);
    write_file(base / "check.curlee",
               "// SPDX-License-Identifier: LicenseRef-Capsize-Proprietary\n"
               "static w: [U8; 4] = ingest(\"\");\n");
    const CapturedRun run = run_cli(
        {"curlee", "check", (base / "check.curlee").string()});
    expect_rejected("empty-path", run, "must be relative");
    fs::remove_all(base, ec);
}

void test_bad_char_path()
{
    std::error_code ec;
    const fs::path base =
        fs::temp_directory_path() / "curlee_ingest_badchar_case";
    fs::remove_all(base, ec);
    fs::create_directories(base, ec);
    expect_rejected(
        "badchar-path", check_ingest(base, "a:b"), "must be relative");
    fs::remove_all(base, ec);
}

void test_non_array_ingest()
{
    std::error_code ec;
    const fs::path base =
        fs::temp_directory_path() / "curlee_ingest_nonarray_case";
    fs::remove_all(base, ec);
    fs::create_directories(base, ec);
    write_file(base / "check.curlee",
               "// SPDX-License-Identifier: LicenseRef-Capsize-Proprietary\n"
               "static x: Int = ingest(\"a.npy\");\n");
    const CapturedRun run = run_cli(
        {"curlee", "check", (base / "check.curlee").string()});
    expect_rejected("nonarray-ingest",
        run,
        "only allowed as a module-level static array");
    fs::remove_all(base, ec);
}

void test_long_declared_length()
{
    std::error_code ec;
    const fs::path base =
        fs::temp_directory_path() / "curlee_ingest_longlen_case";
    fs::remove_all(base, ec);
    fs::create_directories(base, ec);
    write_file(base / "check.curlee",
               "// SPDX-License-Identifier: LicenseRef-Capsize-Proprietary\n"
               "static w: [U8; 12345678901234567890] = "
               "ingest(\"a.npy\");\n");
    const CapturedRun run = run_cli(
        {"curlee", "check", (base / "check.curlee").string()});
    expect_rejected("longlen", run, "invalid declared array length");
    fs::remove_all(base, ec);
}

void test_unknown_element_kind()
{
    std::error_code ec;
    const fs::path base =
        fs::temp_directory_path() / "curlee_ingest_unknownkind_case";
    fs::remove_all(base, ec);
    fs::create_directories(base, ec);
    write_file(base / "real_u8.npy", u8_blob(4));
    write_file(base / "check.curlee",
               "// SPDX-License-Identifier: LicenseRef-Capsize-Proprietary\n"
               "static w: [Foo; 4] = ingest(\"real_u8.npy\");\n");
    const CapturedRun run = run_cli(
        {"curlee", "check", (base / "check.curlee").string()});
    expect_rejected("unknown-kind", run, "element type mismatch");
    fs::remove_all(base, ec);
}

void test_bad_fortran_order_value()
{
    std::error_code ec;
    const fs::path base =
        fs::temp_directory_path() / "curlee_ingest_fortran_case";
    fs::remove_all(base, ec);
    fs::create_directories(base, ec);
    write_file(base / "bad.npy",
               blob_with_dict("{'descr': '|u1', 'fortran_order': -, "
                              "'shape': (4, ), }",
                              4));
    expect_rejected("bad-fortran",
        check_ingest(base, "bad.npy"),
        "bad 'fortran_order' value");
    fs::remove_all(base, ec);
}

void test_ambiguous_import_hint()
{
    std::error_code ec;
    const fs::path parent =
        fs::temp_directory_path() / "curlee_ingest_ambiguous_case";
    fs::remove_all(parent, ec);
    const fs::path dir_a = parent / "a";
    const fs::path dir_b = parent / "b";
    fs::create_directories(dir_a, ec);
    fs::create_directories(dir_b, ec);
    if (ec)
    {
        fail("failed to create ambiguous import tree");
        return;
    }
    write_file(dir_a / "foo.curlee",
               "// SPDX-License-Identifier: LicenseRef-Capsize-Proprietary\n");
    write_file(dir_b / "foo.curlee",
               "// SPDX-License-Identifier: LicenseRef-Capsize-Proprietary\n");

    curlee::resolver::ModuleSearchOptions opts;
    opts.importing_file_dir = dir_a;
    opts.entry_dir = dir_b;
    const std::vector<std::string_view> path{"foo"};
    const auto res = curlee::resolver::resolve_module_path(path, opts);
    if (res.has_value())
    {
        fail("expected ambiguous import to fail");
        fs::remove_all(parent, ec);
        return;
    }
    const auto& diag = res.error();
    if (diag.message != "ambiguous import: 'foo'")
    {
        fail("unexpected ambiguous import message: " + diag.message);
    }
    bool saw_hint = false;
    for (const auto& note : diag.notes)
    {
        if (note.message.find("remove/rename") != std::string::npos)
        {
            saw_hint = true;
        }
    }
    if (!saw_hint)
    {
        fail("expected ambiguous import hint note");
    }
    fs::remove_all(parent, ec);
}

} // namespace

int main()
{
    test_empty_path();
    test_bad_char_path();
    test_non_array_ingest();
    test_long_declared_length();
    test_unknown_element_kind();
    test_bad_fortran_order_value();
    test_ambiguous_import_hint();

    if (g_failures != 0)
    {
        std::cerr << g_failures << " ingest coverage case(s) failed\n";
        return 1;
    }
    std::cout << "OK\n";
    return 0;
}
