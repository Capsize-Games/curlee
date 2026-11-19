// SPDX-License-Identifier: LicenseRef-Capsize-Proprietary
//
// End-to-end tests for `curlee bundle publish/install` (issue #251):
// the local filesystem distribution workflow.
#include <curlee/bundle/bundle.h>
#include <curlee/cli/cli.h>
#include <curlee/vm/chunk_codec.h>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

[[noreturn]] static void fail(const std::string& msg)
{
    std::cerr << "FAIL: " << msg << "\n";
    std::exit(1);
}

static int run_cli(const std::vector<std::string>& argv_storage,
                   std::string& out, std::string& err)
{
    std::ostringstream captured_out;
    std::ostringstream captured_err;

    auto* old_cout = std::cout.rdbuf(captured_out.rdbuf());
    auto* old_cerr = std::cerr.rdbuf(captured_err.rdbuf());

    std::vector<std::string> args = argv_storage;
    std::vector<char*> argv;
    argv.reserve(args.size());
    for (auto& s : args)
    {
        argv.push_back(s.data());
    }

    const int rc = curlee::cli::run(static_cast<int>(argv.size()),
                                    argv.data());

    std::cout.rdbuf(old_cout);
    std::cerr.rdbuf(old_cerr);

    out = captured_out.str();
    err = captured_err.str();
    return rc;
}

static std::filesystem::path temp_path(const std::string& name)
{
    return std::filesystem::temp_directory_path() / name;
}

static std::string slurp(const std::filesystem::path& path)
{
    std::ifstream in(path, std::ios::binary);
    std::ostringstream buffer;
    buffer << in.rdbuf();
    return buffer.str();
}

static curlee::vm::Chunk make_return_int_chunk(std::int64_t v)
{
    using namespace curlee::vm;
    Chunk chunk;
    const curlee::source::Span span{.start = 0, .end = 0};
    chunk.emit_constant(Value::int_v(v), span);
    chunk.emit(OpCode::Return, span);
    return chunk;
}

static std::filesystem::path write_source_bundle(
    const std::filesystem::path& path, std::int64_t value)
{
    using namespace curlee::bundle;
    std::filesystem::remove(path);
    Bundle bundle;
    bundle.manifest.capabilities = {"io.stdout"};
    bundle.bytecode = curlee::vm::encode_chunk(
        make_return_int_chunk(value));
    const auto err = write_bundle(path.string(), bundle);
    if (!err.message.empty())
    {
        fail("setup: expected bundle write to succeed");
    }
    return path;
}

static const char* kWarning =
    "warning: bundle integrity verified; publisher authenticity "
    "not established\n";

static void expect_ok(const std::string& what, int rc,
                      const std::string& err_text)
{
    if (rc != 0)
    {
        fail("expected " + what + " to succeed: " + err_text);
    }
}

static void check_roundtrip(const std::filesystem::path& dir)
{
    const std::string reg = (dir / "registry").string();
    const std::string src =
        write_source_bundle(dir / "src.bundle", 7).string();
    const std::string out = (dir / "out.bundle").string();

    {
        std::string out_text;
        std::string err_text;
        const int rc = run_cli({"curlee", "bundle", "publish",
                                "--registry", reg, "--name",
                                "demo.cli", "--version", "1.0.0", src},
                               out_text, err_text);
        expect_ok("publish", rc, err_text);
        if (out_text !=
            "curlee bundle publish: published demo.cli@1.0.0\n")
        {
            fail("unexpected publish stdout: " + out_text);
        }
        if (err_text != kWarning)
        {
            fail("unexpected publish stderr: " + err_text);
        }
    }

    {
        std::string out_text;
        std::string err_text;
        const int rc = run_cli({"curlee", "bundle", "install",
                                "--registry", reg, "--name",
                                "demo.cli", "--version", "1.0.0", out},
                               out_text, err_text);
        expect_ok("install", rc, err_text);
        const std::string want =
            "curlee bundle install: installed demo.cli@1.0.0 to " +
            out + "\n";
        if (out_text != want)
        {
            fail("unexpected install stdout: " + out_text);
        }
        if (err_text != kWarning)
        {
            fail("unexpected install stderr: " + err_text);
        }
    }

    if (slurp(src) != slurp(out))
    {
        fail("expected installed bytes to match source");
    }

    {
        std::string out_text;
        std::string err_text;
        const int rc = run_cli({"curlee", "bundle", "verify", out},
                               out_text, err_text);
        expect_ok("verify installed", rc, err_text);
        if (out_text != "curlee bundle verify: ok\n")
        {
            fail("unexpected verify stdout: " + out_text);
        }
    }
}

static void check_equals_forms(const std::filesystem::path& dir)
{
    const std::string reg = (dir / "reg_eq").string();
    const std::string src =
        write_source_bundle(dir / "eq.bundle", 1).string();
    const std::string out = (dir / "eq_out.bundle").string();

    {
        std::string out_text;
        std::string err_text;
        const int rc = run_cli({"curlee", "bundle", "publish",
                                "--registry=" + reg, "--name=eq",
                                "--version=2.0.0", src},
                               out_text, err_text);
        expect_ok("equals-form publish", rc, err_text);
        if (out_text != "curlee bundle publish: published eq@2.0.0\n")
        {
            fail("unexpected equals publish stdout: " + out_text);
        }
    }

    {
        std::string out_text;
        std::string err_text;
        const int rc = run_cli({"curlee", "bundle", "install",
                                "--registry=" + reg, "--name=eq",
                                "--version=2.0.0", out},
                               out_text, err_text);
        expect_ok("equals-form install", rc, err_text);
    }

    if (slurp(src) != slurp(out))
    {
        fail("expected equals-form bytes to match");
    }
}

static void check_force_overwrite(const std::filesystem::path& dir)
{
    const std::string reg = (dir / "reg_force").string();
    const std::string src =
        write_source_bundle(dir / "force.bundle", 1).string();
    const std::string out = (dir / "force_out.bundle").string();

    {
        std::string out_text;
        std::string err_text;
        const int setup_rc = run_cli({"curlee", "bundle", "publish",
                                      "--registry", reg, "--name", "f",
                                      "--version", "1.0.0", src},
                                     out_text, err_text);
        expect_ok("setup publish", setup_rc, err_text);
    }
    write_source_bundle(dir / "force.bundle", 2);

    {
        std::string out_text;
        std::string err_text;
        const int rc = run_cli({"curlee", "bundle", "publish",
                                "--registry", reg, "--name", "f",
                                "--version", "1.0.0", src},
                               out_text, err_text);
        if (rc == 0)
        {
            fail("expected duplicate publish to fail");
        }
        if (err_text.find("already published") == std::string::npos)
        {
            fail("expected duplicate stderr: " + err_text);
        }
    }

    {
        std::string out_text;
        std::string err_text;
        const int rc = run_cli({"curlee", "bundle", "publish",
                                "--registry", reg, "--name", "f",
                                "--version", "1.0.0", "--force", src},
                               out_text, err_text);
        expect_ok("forced publish", rc, err_text);
    }

    {
        std::string out_text;
        std::string err_text;
        const int rc = run_cli({"curlee", "bundle", "install",
                                "--registry", reg, "--name", "f",
                                "--version", "1.0.0", out},
                               out_text, err_text);
        expect_ok("install after force", rc, err_text);
    }
    if (slurp(src) != slurp(out))
    {
        fail("expected forced entry to replace the old one");
    }
}

static void check_usage_errors(const std::filesystem::path& dir)
{
    const std::string reg = (dir / "reg_usage").string();
    const std::string src =
        write_source_bundle(dir / "usage.bundle", 1).string();

    const std::vector<std::vector<std::string>> bad_argvs = {
        {"curlee", "bundle", "publish", "--registry"},
        {"curlee", "bundle", "publish", "--name", "n", "--version",
         "1.0.0", "--registry="},
        {"curlee", "bundle", "publish", "--registry", reg, "--name",
         "--version", "1.0.0", src},
        {"curlee", "bundle", "publish", "--registry", reg, "--name=",
         "--version", "1.0.0", src},
        {"curlee", "bundle", "publish", "--registry", reg, "--name",
         "n", "--version", src},
        {"curlee", "bundle", "publish", "--registry", reg, "--name",
         "n", "--version=", src},
        {"curlee", "bundle", "publish", "--registry", reg, "--nope",
         "n", src},
        {"curlee", "bundle", "install", "--registry", reg, "--force",
         "--name", "n", "--version", "1.0.0", src},
        {"curlee", "bundle", "publish", "--name", "n", "--version",
         "1.0.0", src},
        {"curlee", "bundle", "publish", "--registry", reg, "--version",
         "1.0.0", src},
        {"curlee", "bundle", "publish", "--registry", reg, "--name",
         "n", src},
        {"curlee", "bundle", "install", "--registry", reg, "--name",
         "n", "--version", "1.0.0"},
        {"curlee", "bundle", "publish", "--registry", reg, "--name",
         "n", "--version", "1.0.0", src, "extra.bundle"},
    };
    for (const auto& argv_storage : bad_argvs)
    {
        std::string out_text;
        std::string err_text;
        const int rc = run_cli(argv_storage, out_text, err_text);
        if (rc != 2)
        {
            fail("expected usage exit code for bundle distro args");
        }
        if (err_text.empty())
        {
            fail("expected stderr for bundle distro usage error");
        }
    }

    {
        std::string out_text;
        std::string err_text;
        const int rc = run_cli({"curlee", "bundle", "publish",
                                "--registry", reg, "--nope", "n", src},
                               out_text, err_text);
        if (rc != 2 ||
            err_text.find("unknown option: --nope") ==
                std::string::npos)
        {
            fail("expected unknown-option error: " + err_text);
        }
    }

    {
        std::string out_text;
        std::string err_text;
        const int rc = run_cli({"curlee", "bundle"}, out_text,
                               err_text);
        if (rc != 2 ||
            err_text.find("publish|install") == std::string::npos)
        {
            fail("expected bundle usage to mention publish: " +
                 err_text);
        }
    }
}

static void check_runtime_errors(const std::filesystem::path& dir)
{
    const std::string reg = (dir / "reg_err").string();
    const std::string src =
        write_source_bundle(dir / "err.bundle", 3).string();
    const std::string garbage = (dir / "garbage.bundle").string();
    {
        std::ofstream out(garbage, std::ios::binary);
        out << "NOT A BUNDLE\n";
    }

    const std::vector<std::pair<std::vector<std::string>, std::string>>
        cases = {
            {{"curlee", "bundle", "publish", "--registry", reg,
              "--name", "../evil", "--version", "1.0.0", src},
             "invalid bundle name"},
            {{"curlee", "bundle", "publish", "--registry", reg,
              "--name", "n", "--version", "1.0", src},
             "invalid bundle version"},
            {{"curlee", "bundle", "publish", "--registry", reg,
              "--name", "n", "--version", "1.0.0",
              (dir / "absent.bundle").string()},
             "failed to open bundle"},
            {{"curlee", "bundle", "publish", "--registry", reg,
              "--name", "n", "--version", "1.0.0", garbage},
             "source bundle invalid"},
            {{"curlee", "bundle", "install", "--registry", reg,
              "--name", "ghost", "--version", "9.9.9",
              (dir / "x.bundle").string()},
             "not found in registry"},
            {{"curlee", "bundle", "install", "--registry", reg,
              "--name", "n", "--version", "1.0",
              (dir / "x.bundle").string()},
             "invalid bundle version"},
        };
    for (const auto& entry : cases)
    {
        std::string out_text;
        std::string err_text;
        const int rc = run_cli(entry.first, out_text, err_text);
        if (rc != 1)
        {
            fail("expected error exit for: " + entry.second);
        }
        if (err_text.find(entry.second) == std::string::npos)
        {
            fail("expected '" + entry.second + "' in: " + err_text);
        }
    }

    {
        std::string out_text;
        std::string err_text;
        const int setup_rc = run_cli({"curlee", "bundle", "publish",
                                      "--registry", reg, "--name", "rot",
                                      "--version", "1.0.0", src},
                                     out_text, err_text);
        expect_ok("setup publish for corrupt entry", setup_rc,
                  err_text);
        const auto entry_path = std::filesystem::path(reg) / "rot" /
            "1.0.0.bundle";
        std::ofstream out(entry_path, std::ios::binary |
                                          std::ios::trunc);
        out << "CURLEE_BUNDLE\n";
        out.close();
        const int rc = run_cli({"curlee", "bundle", "install",
                                "--registry", reg, "--name", "rot",
                                "--version", "1.0.0",
                                (dir / "rot.bundle").string()},
                               out_text, err_text);
        if (rc != 1 ||
            err_text.find("registry bundle invalid") ==
                std::string::npos)
        {
            fail("expected corrupt-entry error: " + err_text);
        }
    }
}

int main()
{
    namespace fs = std::filesystem;
    const fs::path dir = temp_path("curlee_cli_bundle_distro");
    fs::remove_all(dir);
    fs::create_directories(dir);

    check_roundtrip(dir);
    check_equals_forms(dir);
    check_force_overwrite(dir);
    check_usage_errors(dir);
    check_runtime_errors(dir);

    fs::remove_all(dir);
    std::cout << "OK\n";
    return 0;
}
