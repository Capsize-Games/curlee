// SPDX-License-Identifier: LicenseRef-Capsize-Proprietary
//
// Coverage for bundle verify opcode scanning: struct payloads are
// threaded through the scan (an interop opcode after struct opcodes
// is still rejected), and a truncated MakeStruct operand ends the
// scan safely.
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

namespace fs = std::filesystem;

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

    const int rc =
        curlee::cli::run(static_cast<int>(argv.size()), argv.data());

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

static void check_struct_payload_scan()
{
    using namespace curlee::bundle;

    // Opcode scanning covers struct payloads: a chunk threading through
    // MakeStruct/GetField/SetField before a python interop opcode is
    // still rejected for the interop opcode (not mis-scanned).
    {
        const fs::path dir = temp_path("curlee_cli_bundle_struct_scan");
        fs::remove_all(dir);
        fs::create_directories(dir);

        const fs::path bundle_path = dir / "struct_scan.bundle";
        Bundle bundle;
        bundle.manifest.capabilities = {};
        bundle.manifest.imports = {};

        curlee::vm::Chunk chunk;
        const curlee::source::Span span{.start = 0, .end = 0};
        const auto name_idx = static_cast<std::uint16_t>(
            chunk.add_constant(curlee::vm::Value::string_v("S")));
        const auto field_idx = static_cast<std::uint16_t>(
            chunk.add_constant(curlee::vm::Value::string_v("f")));
        chunk.emit(curlee::vm::OpCode::MakeStruct, span);
        chunk.emit_u16(name_idx, span);
        chunk.emit_u16(1, span);
        chunk.emit_u16(field_idx, span);
        chunk.emit(curlee::vm::OpCode::GetField, span);
        chunk.emit_u16(field_idx, span);
        chunk.emit(curlee::vm::OpCode::SetField, span);
        chunk.emit_u16(field_idx, span);
        chunk.emit(curlee::vm::OpCode::PythonCall, span);
        chunk.emit(curlee::vm::OpCode::Return, span);
        bundle.bytecode = curlee::vm::encode_chunk(chunk);

        const auto write_err = write_bundle(bundle_path.string(),
                                            bundle);
        if (!write_err.message.empty())
        {
            fail("expected bundle write to succeed");
        }

        std::string out;
        std::string err;
        const int rc = run_cli({"curlee", "bundle", "verify",
                                bundle_path.string()},
                               out, err);
        if (rc == 0)
        {
            fail("expected bundle verify to fail for a struct "
                 "payload with interop");
        }
        if (err.find("uses python interop opcode") ==
            std::string::npos)
        {
            fail("expected stderr to mention the python interop opcode");
        }

        fs::remove_all(dir);
    }
}

static void check_truncated_struct_scan()
{
    using namespace curlee::bundle;

    // A truncated MakeStruct operand ends the scan safely instead of
    // over-reading: with no interop opcode present, verify succeeds.
    {
        const fs::path dir =
            temp_path("curlee_cli_bundle_truncated_struct");
        fs::remove_all(dir);
        fs::create_directories(dir);

        const fs::path bundle_path = dir / "truncated.bundle";
        Bundle bundle;
        bundle.manifest.capabilities = {};
        bundle.manifest.imports = {};

        curlee::vm::Chunk chunk;
        const curlee::source::Span span{.start = 0, .end = 0};
        chunk.emit(curlee::vm::OpCode::MakeStruct, span);
        chunk.emit_u16(0, span);
        bundle.bytecode = curlee::vm::encode_chunk(chunk);

        const auto write_err = write_bundle(bundle_path.string(),
                                            bundle);
        if (!write_err.message.empty())
        {
            fail("expected bundle write to succeed");
        }

        std::string out;
        std::string err;
        const int rc = run_cli({"curlee", "bundle", "verify",
                                bundle_path.string()},
                               out, err);
        if (rc != 0)
        {
            fail("expected bundle verify to pass for a truncated "
                 "scan; stderr: " + err);
        }
        if (out != "curlee bundle verify: ok\n")
        {
            fail("unexpected verify stdout for truncated payload: " +
                 out);
        }

        fs::remove_all(dir);
    }
}

int main()
{
    check_struct_payload_scan();
    check_truncated_struct_scan();
    std::cout << "OK\n";
    return 0;
}
