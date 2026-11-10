// SPDX-License-Identifier: LicenseRef-Capsize-Proprietary
// Worker C rank 13: src/cli/cli_impl.ipp bundle-run coverage.
#include <curlee/bundle/bundle.h>
#include <curlee/cli/cli.h>
#include <curlee/vm/chunk_codec.h>
#include <cstdlib>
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
static void expect(bool cond, const char* what)
{
    if (!cond) fail(what);
}
static void contains(const std::string& s, const char* needle)
{
    if (s.find(needle) == std::string::npos)
        fail(std::string("missing: ") + needle + " in: " + s);
}

static int run_cli(std::vector<std::string> args, std::string& out,
                   std::string& err)
{
    std::ostringstream co, ce;
    auto* oo = std::cout.rdbuf(co.rdbuf());
    auto* oe = std::cerr.rdbuf(ce.rdbuf());
    std::vector<char*> argv;
    for (auto& s : args) argv.push_back(s.data());
    int rc = curlee::cli::run(static_cast<int>(argv.size()), argv.data());
    std::cout.rdbuf(oo);
    std::cerr.rdbuf(oe);
    out = co.str();
    err = ce.str();
    return rc;
}

static fs::path make_dir(const char* name)
{
    fs::path dir = fs::temp_directory_path() / name;
    fs::remove_all(dir);
    fs::create_directories(dir);
    return dir;
}
static void write_file(const fs::path& p, const std::string& text)
{
    fs::create_directories(p.parent_path());
    std::ofstream out(p);
    if (!out) fail("write failed");
    out << text;
}
static curlee::vm::Chunk return_chunk()
{
    curlee::vm::Chunk chunk;
    chunk.emit_constant(curlee::vm::Value::int_v(0));
    chunk.emit(curlee::vm::OpCode::Return);
    return chunk;
}
static fs::path make_bundle(const fs::path& dir,
                            std::vector<std::string> caps)
{
    curlee::bundle::Bundle bundle;
    bundle.manifest.capabilities = caps;
    bundle.manifest.imports = {};
    bundle.bytecode = curlee::vm::encode_chunk(return_chunk());
    fs::path path = dir / "ok.bundle";
    auto err = curlee::bundle::write_bundle(path.string(), bundle);
    if (!err.message.empty()) fail("bundle write: " + err.message);
    return path;
}

static void check_bundle_graphics_no_cap()
{
    auto dir = make_dir("curlee_cov_c_bundle_gfx_no_cap");
    write_file(dir / "main.curlee", "fn main() -> Int { return 0; }\n");
    auto bundle = make_bundle(dir, {});
    std::string out, err;
    int rc = run_cli({"curlee", "run", "--graphics=window", "--bundle",
                      bundle.string(), (dir / "main.curlee").string()},
                     out, err);
    expect(rc != 0, "bundle gfx no cap rc");
    contains(err, "capability not granted: gfx.window");
    contains(err, "grant it with: curlee run --graphics=window");
    fs::remove_all(dir);
}

static void check_bundle_graphics_with_cap()
{
    auto dir = make_dir("curlee_cov_c_bundle_gfx_cap");
    write_file(dir / "main.curlee", "fn main() -> Int { return 0; }\n");
    auto bundle = make_bundle(dir, {});
    std::string out, err;
    int rc = run_cli({"curlee", "run", "--graphics=window", "--cap",
                      "gfx.window", "--bundle", bundle.string(),
                      (dir / "main.curlee").string()},
                     out, err);
    expect(rc == 0, "bundle gfx with cap rc");
    contains(out, "0");
    fs::remove_all(dir);
}

static void check_bundle_missing_entry()
{
    auto dir = make_dir("curlee_cov_c_bundle_missing");
    auto bundle = make_bundle(dir, {});
    std::string out, err;
    int rc = run_cli({"curlee", "run", "--bundle", bundle.string(),
                      (dir / "nope.curlee").string()},
                     out, err);
    expect(rc != 0, "bundle missing entry rc");
    expect(!err.empty(), "bundle missing entry err");
    fs::remove_all(dir);
}

static void check_bundle_plain_success()
{
    auto dir = make_dir("curlee_cov_c_bundle_plain");
    write_file(dir / "main.curlee", "fn main() -> Int { return 0; }\n");
    auto bundle = make_bundle(dir, {});
    std::string out, err;
    int rc = run_cli({"curlee", "run", "--bundle", bundle.string(),
                      (dir / "main.curlee").string()},
                     out, err);
    expect(rc == 0, "bundle plain rc");
    fs::remove_all(dir);
}

int main()
{
    check_bundle_graphics_no_cap();
    check_bundle_graphics_with_cap();
    check_bundle_missing_entry();
    check_bundle_plain_success();
    std::cout << "OK\n";
    return 0;
}
