// SPDX-License-Identifier: Apache-2.0
//
// Coverage for trust-manifest codec, CLI trust-manifest/overflow options,
// hosted-c trust output, and bundle proof edge cases (issue #381).
#include <cstdlib>
#include <curlee/bundle/bundle.h>
#include <curlee/cli/cli.h>
#include <curlee/cli/trust_manifest.h>
#include <curlee/source/span.h>
#include <curlee/vm/bytecode.h>
#include <curlee/vm/chunk_codec.h>
#include <curlee/vm/value.h>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <unistd.h>
#include <vector>

namespace cli = curlee::cli;
namespace fs = std::filesystem;
namespace ver = curlee::verification;

namespace
{

[[noreturn]] void fail(const std::string& msg)
{
    std::cerr << "FAIL: " << msg << "\n";
    std::exit(1);
}

void expect(bool cond, const std::string& msg)
{
    if (!cond)
    {
        fail(msg);
    }
}

struct CapturedRun
{
    int rc = 0;
    std::string out;
    std::string err;
};

CapturedRun run_cli(std::vector<std::string> args)
{
    std::ostringstream out;
    std::ostringstream err;
    std::streambuf* old_out = std::cout.rdbuf(out.rdbuf());
    std::streambuf* old_err = std::cerr.rdbuf(err.rdbuf());
    std::vector<char*> argv;
    argv.reserve(args.size());
    for (auto& s : args)
    {
        argv.push_back(s.data());
    }
    CapturedRun res;
    res.rc = cli::run(static_cast<int>(argv.size()), argv.data());
    std::cout.rdbuf(old_out);
    std::cerr.rdbuf(old_err);
    res.out = out.str();
    res.err = err.str();
    return res;
}

fs::path work_dir(const std::string& name)
{
    const auto pid = static_cast<unsigned long>(::getpid());
    const fs::path p =
        fs::temp_directory_path() /
        ("curlee_v112_trust_" + name + "_" + std::to_string(pid));
    std::error_code ec;
    fs::create_directories(p, ec);
    expect(!ec, "create temp dir");
    return p;
}

void write_file(const fs::path& path, const std::string& text)
{
    std::ofstream f(path, std::ios::binary | std::ios::trunc);
    f << text;
    expect(static_cast<bool>(f), "write file " + path.string());
}

curlee::vm::Chunk return_int_chunk(std::int64_t v)
{
    curlee::vm::Chunk c;
    const curlee::source::Span s{.start = 0, .end = 0};
    c.emit_constant(curlee::vm::Value::int_v(v), s);
    c.emit(curlee::vm::OpCode::Return, s);
    return c;
}

void check_codec_edges()
{
    cli::TrustManifest m;
    m.unproven_accesses.push_back({.start = 1, .end = 2});
    m.unproven_accesses.push_back({.start = 3, .end = 4});
    m.narrowing_stores.push_back(ver::UnprovenNarrowingStore{{5, 6}});
    m.narrowing_stores.push_back(ver::UnprovenNarrowingStore{{7, 8}});
    const std::string proof = cli::encode_trust_proof(m);
    const auto decoded = cli::decode_trust_proof(proof);
    expect(decoded.has_value() && decoded->unproven_accesses.size() == 2 &&
               decoded->narrowing_stores.size() == 2,
           "multi-item access and narrowing round-trip");

    cli::TrustManifest narrow_only;
    narrow_only.narrowing_stores.push_back(
        ver::UnprovenNarrowingStore{{1, 2}});
    expect(narrow_only.has_unproven(), "narrowing-only has_unproven");

    for (const char* bad : {"trust/v1;access=1a-2;", "trust/v1;access=1-x;",
                            "trust/v1;extern=fn:boot@;"})
    {
        expect(!cli::decode_trust_proof(bad).has_value(),
               std::string("malformed proof rejected: ") + bad);
    }
}

void check_narrow_only_deny()
{
    const fs::path dir = work_dir("narrowonly");
    const std::string src = (dir / "t.curlee").string();
    write_file(src,
               "fn main() -> Int {\n"
               "  let q: [U8; 8] = [0; 8];\n"
               "  let i: Int = 0;\n"
               "  while (i < 8) { q[0] = i; i = i + 1; }\n"
               "  return 0;\n"
               "}\n");
    for (const char* cmd : {"check", "run", "build"})
    {
        std::vector<std::string> args = {"curlee", cmd, "--deny-unproven"};
        if (std::string(cmd) == "build")
        {
            args.push_back("-o");
            args.push_back((dir / "t.c").string());
        }
        args.push_back(src);
        const auto res = run_cli(args);
        expect(res.rc == 1 &&
                   res.err.find("denied by --deny-unproven") !=
                       std::string::npos,
               std::string("narrow-only denied on ") + cmd);
    }
}

void check_strict_overflow_forms()
{
    const fs::path dir = work_dir("soforms");
    const std::string clean = (dir / "clean.curlee").string();
    const std::string add = (dir / "add.curlee").string();
    write_file(clean, "fn main() -> Int { return 7; }\n");
    write_file(add, "fn add(a: Int, b: Int) -> Int { return a + b; }\n"
                    "fn main() -> Int { return add(1, 2); }\n");

    for (const char* cmd : {"run", "build"})
    {
        auto invoke = [&](std::vector<std::string> a, const std::string& p)
        {
            if (std::string(cmd) == "build")
            {
                a.push_back("-o");
                a.push_back((dir / "out.c").string());
            }
            a.push_back(p);
            return run_cli(a);
        };
        expect(invoke({"curlee", cmd, "--strict-overflow=warn"}, add).rc == 0,
               std::string(cmd) + " --strict-overflow=warn on add");
        const auto warn_sp =
            invoke({"curlee", cmd, "--strict-overflow", "warn"}, clean);
        expect(warn_sp.rc == 0,
               std::string(cmd) + " --strict-overflow warn on clean");
        expect(
            invoke({"curlee", cmd, "--strict-overflow", "bogus"}, clean).rc ==
                2,
            std::string(cmd) + " --strict-overflow bogus usage error");
        expect(run_cli({"curlee", cmd, "--strict-overflow"}).rc == 2,
               std::string(cmd) + " --strict-overflow missing arg");
    }
}

void check_hosted_trust_and_bundle_edges()
{
    const fs::path dir = work_dir("hostedbundle");
    const std::string loop = (dir / "loop.curlee").string();
    const std::string clean = (dir / "clean.curlee").string();
    write_file(loop, "fn main() -> Int {\n"
                     "  let q: [Int; 8] = [0; 8];\n"
                     "  let i: Int = 0;\n"
                     "  while (i < 8) { q[i] = 1; i = i + 1; }\n"
                     "  return 0;\n"
                     "}\n");
    write_file(clean, "fn main() -> Int { return 7; }\n");

    const auto to_file =
        run_cli({"curlee", "build", "--target", "hosted-c", "-o",
                 (dir / "t.c").string(), loop});
    expect(to_file.rc == 0 &&
               to_file.out.find("curlee trust manifest:") != std::string::npos,
           "hosted-c file prints trust manifest");
    const auto to_out =
        run_cli({"curlee", "build", "--target", "hosted-c", "-o", "-", loop});
    expect(to_out.rc == 0 &&
               to_out.out.find("curlee trust manifest:") == std::string::npos,
           "hosted-c stdout omits trust manifest");

    curlee::bundle::Bundle b;
    b.bytecode = curlee::vm::encode_chunk(return_int_chunk(7));
    const fs::path empty_p = dir / "empty.bundle";
    b.manifest.proof = "";
    expect(curlee::bundle::write_bundle(empty_p.string(), b).message.empty(),
           "write empty-proof bundle");
    expect(run_cli({"curlee", "run", "--deny-unproven", "--bundle",
                    empty_p.string(), clean})
                   .rc == 1,
           "empty proof denied");
    const auto empty_run =
        run_cli({"curlee", "run", "--bundle", empty_p.string(), clean});
    expect(empty_run.rc == 0, "empty proof runs without deny");

    const fs::path bad_p = dir / "bad.bundle";
    b.manifest.proof = "not-a-proof";
    expect(curlee::bundle::write_bundle(bad_p.string(), b).message.empty(),
           "write garbled-proof bundle");
    expect(run_cli({"curlee", "run", "--bundle", bad_p.string(), clean}).rc ==
               0,
           "garbled proof runs without deny");
}

} // namespace

int main()
{
    check_codec_edges();
    check_narrow_only_deny();
    check_strict_overflow_forms();
    check_hosted_trust_and_bundle_edges();
    std::cout << "coverage_v112_trust_cli_tests: all passed\n";
    return 0;
}
