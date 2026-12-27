// SPDX-License-Identifier: Apache-2.0
//
// End-to-end phase I-B tests: `<f4`/`<f8` `.npy` ingestion into
// `[F32; N]`/`[F64; N]` statics through the real CLI — check, VM run,
// freestanding-C emission — plus the verifier exposure (exact values at
// constant indices, `[min, max]` bounds at variable indices over the
// `(r, e)` Real carrier) and the fail-closed sad/bad paths (non-finite
// payloads, kind/shape mismatch, truncation, bad magic, oversize,
// symlink escape, empty file).
#include <bit>
#include <cstdint>
#include <cstdlib>
#include <curlee/cli/cli.h>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <unistd.h>
#include <vector>

namespace fs = std::filesystem;

[[noreturn]] static void fail(const std::string& msg)
{
    std::cerr << "FAIL: " << msg << "\n";
    std::exit(1);
}

struct CapturedRun
{
    int rc = 0;
    std::string out;
    std::string err;
};

static CapturedRun run_cli_capture(const std::vector<std::string>& args_in)
{
    std::ostringstream captured_out;
    std::ostringstream captured_err;
    std::streambuf* old_out = std::cout.rdbuf(captured_out.rdbuf());
    std::streambuf* old_err = std::cerr.rdbuf(captured_err.rdbuf());
    std::vector<std::string> args = args_in;
    std::vector<char*> argv;
    argv.reserve(args.size());
    for (auto& s : args)
    {
        argv.push_back(s.data());
    }
    argv.push_back(nullptr);
    const int rc =
        curlee::cli::run(static_cast<int>(args.size()), argv.data());
    std::cout.rdbuf(old_out);
    std::cerr.rdbuf(old_err);
    return CapturedRun{rc, captured_out.str(), captured_err.str()};
}

static void expect_contains(const std::string& haystack,
                            const std::string& needle, const std::string& what)
{
    if (haystack.find(needle) == std::string::npos)
    {
        fail("expected " + what + " to contain '" + needle + "'\n---\n" +
             haystack + "\n---");
    }
}

static void write_binary_file(const fs::path& path, const std::string& bytes)
{
    std::error_code ec;
    fs::create_directories(path.parent_path(), ec);
    if (ec)
    {
        fail("failed to create directories for: " + path.string() + ": " +
             ec.message());
    }
    std::ofstream f(path, std::ios::binary | std::ios::trunc);
    if (!f)
    {
        fail("failed to open file: " + path.string());
    }
    f.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    if (!f)
    {
        fail("failed to write file: " + path.string());
    }
}

static std::string read_file(const fs::path& path)
{
    std::ifstream f(path, std::ios::binary);
    if (!f)
    {
        fail("failed to open file: " + path.string());
    }
    std::ostringstream ss;
    ss << f.rdbuf();
    return ss.str();
}

static fs::path test_dir(const std::string& name)
{
    const auto pid = static_cast<unsigned long>(::getpid());
    return fs::temp_directory_path() /
           ("curlee_cli_ingest_float_" + name + "_" + std::to_string(pid));
}

// Minimal `.npy` v1.0 encoder over raw payload bytes (byte-identical to
// scripts/make_npy_fixture.py for the same descr/shape/payload).
static std::string build_npy(const std::string& descr,
                             const std::string& shape,
                             const std::string& payload)
{
    const std::string dict = "{'descr': '" + descr +
                             "', 'fortran_order': False, 'shape': " + shape +
                             ", }";
    const std::size_t padding = (64 - (10 + dict.size() + 1) % 64) % 64;
    const std::string header = dict + std::string(padding, ' ') + "\n";
    std::string out;
    out += "\x93NUMPY";
    out.push_back(static_cast<char>(1));
    out.push_back(static_cast<char>(0));
    const auto hlen = static_cast<std::uint16_t>(header.size());
    out.push_back(static_cast<char>(hlen & 0xFF));
    out.push_back(static_cast<char>((hlen >> 8) & 0xFF));
    out += header;
    out += payload;
    return out;
}

static std::string f64_payload(const std::vector<double>& values)
{
    std::string payload;
    for (const double v : values)
    {
        const std::uint64_t bits = std::bit_cast<std::uint64_t>(v);
        for (int b = 0; b < 8; ++b)
        {
            payload.push_back(static_cast<char>((bits >> (8 * b)) & 0xFFULL));
        }
    }
    return payload;
}

static std::string f32_payload(const std::vector<float>& values)
{
    std::string payload;
    for (const float v : values)
    {
        const std::uint32_t bits = std::bit_cast<std::uint32_t>(v);
        for (int b = 0; b < 4; ++b)
        {
            payload.push_back(static_cast<char>((bits >> (8 * b)) & 0xFFU));
        }
    }
    return payload;
}

// W_f64.bin weights used across cases: [1.5, -0.5, 3.25, 0.0] (bounds
// [-0.5, 3.25]); W_f32: [0.5F, -1.25F, 2.0F, 0.25F].
static const char* kHappySource =
    "static W: [F32; 4] = ingest(\"wf32.npy\");\n"
    "static V: [F64; 4] = ingest(\"wf64.npy\");\n"
    "fn main() -> Int {\n"
    "  let a: F32 = W[0] + W[2];\n"
    "  let b: F64 = V[0] * 2.0;\n"
    "  if (a > f32(2.0)) { if (b > 2.0) { return 0; } }\n"
    "  return 7;\n"
    "}\n";

static void expect_check_fails(const fs::path& dir, const std::string& needle,
                               const std::string& what)
{
    const auto res = run_cli_capture(
        {"curlee", "check", "--strict-loops", (dir / "t.curlee").string()});
    if (res.rc == 0)
    {
        fail("expected check to fail for " + what + " but it passed");
    }
    expect_contains(res.err + res.out, needle, what + " diagnostic");
}

int main()
{
    // Happy: [F32; 4] + rank-2-flattened [F64; 4] ingest, check, run, C.
    {
        const fs::path dir = test_dir("happy");
        write_binary_file(dir / "wf32.npy",
                          build_npy("<f4", "(4,)",
                                    f32_payload({0.5F, -1.25F, 2.0F, 0.25F})));
        write_binary_file(
            dir / "wf64.npy",
            build_npy("<f8", "(2, 2)", f64_payload({1.5, -0.5, 3.25, 0.0})));
        write_binary_file(dir / "t.curlee", kHappySource);

        const auto check =
            run_cli_capture({"curlee", "check", "--strict-loops",
                             (dir / "t.curlee").string()});
        if (check.rc != 0)
        {
            fail("expected float ingest check to pass:\n" + check.err);
        }
        const auto run = run_cli_capture({"curlee", "run", "--fuel", "100000",
                                          (dir / "t.curlee").string()});
        if (run.rc != 0)
        {
            fail("expected float ingest run to pass:\n" + run.err);
        }
        expect_contains(run.out, "curlee run: result 0", "VM result");

        const fs::path c_path = dir / "out.c";
        const auto build = run_cli_capture(
            {"curlee", "build", "--target", "freestanding-c", "-o",
             c_path.string(), (dir / "t.curlee").string()});
        if (build.rc != 0)
        {
            fail("expected freestanding-c build to pass:\n" + build.err);
        }
        const std::string c_text = read_file(c_path);
        expect_contains(c_text,
                        "static float W[4] = {0.5f, -1.25f, 2.0f, 0.25f};",
                        "generated C F32 weights");
        expect_contains(c_text, "static double V[4] = {1.5, -0.5, 3.25, 0.0};",
                        "generated C F64 weights");
    }

    // Verifier: exact constant-index scaling proves; a false bound on the
    // same product is rejected against the actual ingested value.
    {
        const fs::path dir = test_dir("constidx");
        write_binary_file(
            dir / "wf64.npy",
            build_npy("<f8", "(4,)", f64_payload({1.5, -0.5, 3.25, 0.0})));
        write_binary_file(dir / "positive.curlee",
                          "static V: [F64; 4] = ingest(\"wf64.npy\");\n"
                          "fn scaled(x: F64) -> F64\n"
                          "  [ requires x >= 0.0; requires x <= 10.0;"
                          " ensures result >= 0.0; ] {\n"
                          "  return V[0] * x;\n"
                          "}\n"
                          "fn main() -> Int { return 0; }\n");
        const auto ok = run_cli_capture({"curlee", "check", "--strict-loops",
                                         (dir / "positive.curlee").string()});
        if (ok.rc != 0)
        {
            fail("expected exact constant-index scaling to prove:\n" + ok.err);
        }

        write_binary_file(dir / "t.curlee",
                          "static V: [F64; 4] = ingest(\"wf64.npy\");\n"
                          "fn scaled(x: F64) -> F64\n"
                          "  [ requires x >= 0.0; requires x <= 10.0;"
                          " ensures result <= 1.0; ] {\n"
                          "  return V[0] * x;\n"
                          "}\n"
                          "fn main() -> Int { return 0; }\n");
        expect_check_fails(dir, "ensures clause not satisfied",
                           "false constant-index bound");
    }

    // Verifier: variable-index bounds prove; exceeding the payload max
    // is rejected.
    {
        const fs::path dir = test_dir("varidx");
        write_binary_file(
            dir / "wf64.npy",
            build_npy("<f8", "(4,)", f64_payload({1.5, -0.5, 3.25, 0.0})));
        write_binary_file(
            dir / "t.curlee",
            "static V: [F64; 4] = ingest(\"wf64.npy\");\n"
            "fn at(i: Int) -> F64\n"
            "  [ requires i >= 0; requires i <= 3;"
            " ensures result >= -0.5; ensures result <= 3.25; ] {\n"
            "  return V[i];\n"
            "}\n"
            "fn main() -> Int { return 0; }\n");
        const auto ok = run_cli_capture({"curlee", "check", "--strict-loops",
                                         (dir / "t.curlee").string()});
        if (ok.rc != 0)
        {
            fail("expected payload bounds to prove at variable index:\n" +
                 ok.err);
        }
        write_binary_file(dir / "t.curlee",
                          "static V: [F64; 4] = ingest(\"wf64.npy\");\n"
                          "fn at(i: Int) -> F64\n"
                          "  [ requires i >= 0; requires i <= 3;"
                          " ensures result <= 3.0; ] {\n"
                          "  return V[i];\n"
                          "}\n"
                          "fn main() -> Int { return 0; }\n");
        expect_check_fails(dir, "ensures clause not satisfied",
                           "bound tighter than payload max");
    }

    // Nonlinear wall: a mixed float/Int contract signature fails closed
    // (bilinear weight-by-variable products stay outside the fragment).
    {
        const fs::path dir = test_dir("bilinear");
        write_binary_file(
            dir / "wf64.npy",
            build_npy("<f8", "(4,)", f64_payload({1.5, -0.5, 3.25, 0.0})));
        write_binary_file(dir / "t.curlee",
                          "static V: [F64; 4] = ingest(\"wf64.npy\");\n"
                          "fn dot(x: F64, i: Int) -> F64\n"
                          "  [ requires x >= 0.0; requires x <= 1.0;"
                          " requires i >= 0; requires i <= 3; ] {\n"
                          "  return V[i] * x;\n"
                          "}\n"
                          "fn main() -> Int { return 0; }\n");
        expect_check_fails(dir, "mixes floating-point", "bilinear product");
    }

    // Bad: NaN and -Inf payloads never enter a verified program.
    {
        const fs::path dir = test_dir("nan");
        const double nan = std::bit_cast<double>(0x7FF8000000000000ULL);
        write_binary_file(
            dir / "w.npy",
            build_npy("<f8", "(3,)", f64_payload({1.0, nan, 2.0})));
        write_binary_file(dir / "t.curlee",
                          "static V: [F64; 3] = ingest(\"w.npy\");\n"
                          "fn main() -> Int { return 0; }\n");
        expect_check_fails(dir, "non-finite element 1 in '<f8' payload (NaN",
                           "NaN payload");
    }
    {
        const fs::path dir = test_dir("inf");
        const float neg_inf = std::bit_cast<float>(0xFF800000U);
        write_binary_file(
            dir / "w.npy",
            build_npy("<f4", "(2,)", f32_payload({neg_inf, 1.0F})));
        write_binary_file(dir / "t.curlee",
                          "static W: [F32; 2] = ingest(\"w.npy\");\n"
                          "fn main() -> Int { return 0; }\n");
        expect_check_fails(dir, "non-finite element 0 in '<f4' payload (Inf",
                           "-Inf payload");
    }

    // Sad: kind mismatch, shape mismatch, truncated, bad magic, empty,
    // oversized (header-only), symlink escape all fail closed.
    {
        const fs::path dir = test_dir("kindmismatch");
        write_binary_file(
            dir / "w.npy",
            build_npy("<f4", "(4,)", f32_payload({0.5F, 1.0F, 2.0F, 3.0F})));
        write_binary_file(dir / "t.curlee",
                          "static V: [F64; 4] = ingest(\"w.npy\");\n"
                          "fn main() -> Int { return 0; }\n");
        expect_check_fails(dir, "element type mismatch", "f4 declared as F64");
    }
    {
        const fs::path dir = test_dir("shapemismatch");
        write_binary_file(
            dir / "w.npy",
            build_npy("<f8", "(4,)", f64_payload({1.0, 2.0, 3.0, 4.0})));
        write_binary_file(dir / "t.curlee",
                          "static V: [F64; 3] = ingest(\"w.npy\");\n"
                          "fn main() -> Int { return 0; }\n");
        expect_check_fails(dir, "shape mismatch", "declared length mismatch");
    }
    {
        const fs::path dir = test_dir("truncated");
        std::string blob =
            build_npy("<f8", "(4,)", f64_payload({1.0, 2.0, 3.0, 4.0}));
        blob.resize(blob.size() - 8);
        write_binary_file(dir / "w.npy", blob);
        write_binary_file(dir / "t.curlee",
                          "static V: [F64; 4] = ingest(\"w.npy\");\n"
                          "fn main() -> Int { return 0; }\n");
        expect_check_fails(dir, "truncated payload",
                           "truncated float payload");
    }
    {
        const fs::path dir = test_dir("badmagic");
        std::string blob = build_npy("<f8", "(1,)", f64_payload({1.0}));
        blob[0] = static_cast<char>(0x94);
        write_binary_file(dir / "w.npy", blob);
        write_binary_file(dir / "t.curlee",
                          "static V: [F64; 1] = ingest(\"w.npy\");\n"
                          "fn main() -> Int { return 0; }\n");
        expect_check_fails(dir, "bad magic", "bad magic float blob");
    }
    {
        const fs::path dir = test_dir("empty");
        write_binary_file(dir / "w.npy", "");
        write_binary_file(dir / "t.curlee",
                          "static V: [F64; 1] = ingest(\"w.npy\");\n"
                          "fn main() -> Int { return 0; }\n");
        expect_check_fails(dir, "truncated .npy preamble", "empty float blob");
    }
    {
        const fs::path dir = test_dir("oversized");
        // Header-only: 70000 <f8 elements = 560000 bytes > 512 KiB cap,
        // decidable from the header before any payload is needed.
        write_binary_file(dir / "w.npy", build_npy("<f8", "(70000,)", ""));
        write_binary_file(dir / "t.curlee",
                          "static V: [F64; 70000] = ingest(\"w.npy\");\n"
                          "fn main() -> Int { return 0; }\n");
        expect_check_fails(dir, "exceeds the 524288-byte (512 KiB) limit",
                           "oversized float blob");
    }
    {
        const fs::path dir = test_dir("symlink");
        const fs::path outside = test_dir("symlink_outside");
        write_binary_file(outside / "outside.npy",
                          build_npy("<f8", "(1,)", f64_payload({1.0})));
        std::error_code ec;
        fs::create_directories(dir, ec);
        fs::create_symlink(outside / "outside.npy", dir / "link.npy", ec);
        if (ec)
        {
            fail("failed to create escaping symlink: " + ec.message());
        }
        write_binary_file(dir / "t.curlee",
                          "static V: [F64; 1] = ingest(\"link.npy\");\n"
                          "fn main() -> Int { return 0; }\n");
        expect_check_fails(dir, "resolves outside the declaring directory",
                           "escaping symlink float blob");
    }

    std::cout << "cli_check_ingest_float_tests: ok\n";
    return 0;
}
