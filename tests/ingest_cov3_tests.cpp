// SPDX-License-Identifier: Apache-2.0
//
// Coverage round 3 for src/resolver/ingest.cpp: the non-ingest
// early-out (scalar node and plain array literal), slice-typed forged
// statics, absolute and dotdot paths, C0 control bytes, every accepted
// element-kind success arm (Int/U16/U32), the U64 value-domain matrix
// (2^63 bound, 2^32 gate, success), declared/blob kind mismatch, shape
// mismatch, the element/byte ceilings, and truncated payloads.
#include <curlee/parser/ast.h>
#include <curlee/resolver/ingest.h>
#include <curlee/source/source_file.h>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <optional>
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
               ("ingest_cov3_" + std::to_string(::getpid()));
        std::error_code ec;
        fs::remove_all(path, ec);
        fs::create_directories(path, ec);
    }
};

void write_bytes(const fs::path& path, const std::vector<std::uint8_t>& data)
{
    std::ofstream f(path, std::ios::binary | std::ios::trunc);
    if (!f)
    {
        std::cerr << "FAIL: cannot open " << path.string() << "\n";
        ++g_failures;
        return;
    }
    f.write(reinterpret_cast<const char*>(data.data()),
            static_cast<std::streamsize>(data.size()));
}

// Minimal v1.0 `.npy` with caller-supplied dict and payload.
std::vector<std::uint8_t> npy_blob(const std::string& dict,
                                   const std::vector<std::uint8_t>& payload)
{
    std::string header = dict;
    const std::size_t base = 10 + header.size() + 1;
    header.append((64 - base % 64) % 64, ' ');
    header.push_back('\n');
    std::vector<std::uint8_t> out{0x93, 'N', 'U', 'M', 'P', 'Y', 1, 0};
    out.push_back(static_cast<std::uint8_t>(header.size() & 0xFF));
    out.push_back(static_cast<std::uint8_t>((header.size() >> 8) & 0xFF));
    out.insert(out.end(), header.begin(), header.end());
    out.insert(out.end(), payload.begin(), payload.end());
    return out;
}

std::string dict_for(const std::string& descr, const std::string& shape)
{
    return "{'descr': '" + descr + "', 'fortran_order': False, 'shape': " +
           shape + ", }";
}

std::vector<std::uint8_t> u64_payload(std::uint64_t v)
{
    std::vector<std::uint8_t> out;
    for (int i = 0; i < 8; ++i)
    {
        out.push_back(static_cast<std::uint8_t>((v >> (8 * i)) & 0xFF));
    }
    return out;
}

curlee::parser::StaticVarDecl make_ingest_decl(const char* type_name,
                                               const char* array_len,
                                               const std::string& ingest_path)
{
    curlee::parser::StaticVarDecl decl;
    decl.name = "cov3_static";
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
run_apply(curlee::parser::Program& program, const std::string& src_path)
{
    curlee::source::SourceFile source{.path = src_path, .contents = ""};
    return curlee::resolver::apply_ingest(program, source);
}

std::optional<curlee::diag::Diagnostic>
run_decl(curlee::parser::StaticVarDecl decl, const std::string& src_path,
         curlee::parser::Program* saved = nullptr)
{
    curlee::parser::Program program;
    program.statics.push_back(std::move(decl));
    auto err = run_apply(program, src_path);
    if (saved != nullptr)
    {
        *saved = std::move(program);
    }
    return err;
}

void check_non_ingest_is_ignored(TempDir& dir)
{
    const std::string src =
        (dir.path / "main.curlee").string();
    // Scalar node under an array type: not an ingest literal at all.
    {
        curlee::parser::StaticVarDecl decl;
        decl.name = "plain";
        decl.type.name = "u8";
        decl.type.array_len = std::string("1");
        decl.value.node = curlee::parser::IntExpr{.lexeme = "0"};
        expect(!run_decl(std::move(decl), src).has_value(),
               "scalar node is not ingest");
    }
    // Array literal without the ingest flag: left alone, no error.
    {
        curlee::parser::StaticVarDecl decl;
        decl.name = "plain";
        decl.type.name = "u8";
        decl.type.array_len = std::string("1");
        curlee::parser::ArrayLiteralExpr arr;
        auto placeholder = std::make_unique<curlee::parser::Expr>();
        placeholder->node = curlee::parser::IntExpr{.lexeme = "0"};
        arr.value = std::move(placeholder);
        arr.is_ingest = false;
        decl.value.node = std::move(arr);
        expect(!run_decl(std::move(decl), src).has_value(),
               "non-ingest array is ignored");
    }
}

void check_slice_static_rejected(TempDir& dir)
{
    // Forged slice-typed static (the parser never emits this for a
    // static): is_array() holds via is_slice but there is no length.
    curlee::parser::StaticVarDecl decl =
        make_ingest_decl("u8", nullptr, "x.npy");
    decl.type.is_slice = true;
    auto err = run_decl(std::move(decl),
                        (dir.path / "main.curlee").string());
    expect(err.has_value(), "slice static must fail");
    expect(err.has_value() &&
               err->message == "ingest is only allowed as a module-level "
                               "static array initializer",
           "slice static message");
}

void check_path_edges(TempDir& dir)
{
    const std::string src = (dir.path / "main.curlee").string();
    {
        auto err = run_decl(make_ingest_decl("u8", "1", "/abs/x.npy"), src);
        expect(err.has_value(), "absolute path must fail");
        expect(err.has_value() &&
                   err->message == "ingest path must be relative and must "
                                           "not contain '..'",
               "absolute path message");
    }
    {
        auto err = run_decl(make_ingest_decl("u8", "1", "a/../b.npy"), src);
        expect(err.has_value(), "dotdot path must fail");
        expect(err.has_value() &&
                   err->message == "ingest path must be relative and must "
                                           "not contain '..'",
               "dotdot path message");
    }
    {
        // C0 control byte (the DEL arm is covered elsewhere).
        auto err = run_decl(make_ingest_decl("u8", "1", "a\x01"
                                                           "b"),
                            src);
        expect(err.has_value(), "C0 path must fail");
        expect(err.has_value() &&
                   err->message ==
                       "ingest path must not contain control characters",
               "C0 path message");
    }
    {
        // Tilde alone is rejected lexically.
        auto err = run_decl(make_ingest_decl("u8", "1", "~"), src);
        expect(err.has_value(), "tilde path must fail");
    }
}

void check_kind_success_matrix(TempDir& dir)
{
    const std::string src = (dir.path / "main.curlee").string();
    const struct
    {
        const char* type_name;
        const char* descr;
        std::vector<std::uint8_t> payload;
    } cases[] = {
        {"Int", "<i8", u64_payload(42)},
        {"U16", "<u2", {0x34, 0x12}},
        {"U32", "<u4", {0x78, 0x56, 0x34, 0x12}},
        {"U64", "<u8", u64_payload(4294967295ULL)},
    };
    for (const auto& c : cases)
    {
        write_bytes(dir.path / (std::string(c.type_name) + ".npy"),
                    npy_blob(dict_for(c.descr, "(1,)"), c.payload));
        curlee::parser::Program program;
        auto err = run_decl(
            make_ingest_decl(c.type_name, "1",
                             std::string(c.type_name) + ".npy"),
            src, &program);
        expect(!err.has_value(),
               std::string("ingest success for ") + c.type_name +
                   (err.has_value() ? (": " + err->message) : ""));
    }
}

void check_u64_domain(TempDir& dir)
{
    const std::string src = (dir.path / "main.curlee").string();
    // Value >= 2^63: not representable in the VM.
    {
        auto payload = u64_payload(1);
        auto big = u64_payload(0xFFFFFFFFFFFFFFFFULL);
        payload.insert(payload.end(), big.begin(), big.end());
        write_bytes(dir.path / "big.npy",
                    npy_blob(dict_for("<u8", "(2,)"), payload));
        auto err = run_decl(make_ingest_decl("U64", "2", "big.npy"), src);
        expect(err.has_value(), "2^63 value must fail");
        expect(err.has_value() &&
                   err->message.find("64-bit signed range") !=
                       std::string::npos,
               "2^63 message");
    }
    // Value in [2^32, 2^63): outside the Int->U64 construction gate.
    {
        auto payload = u64_payload(0x100000000ULL);
        write_bytes(dir.path / "wide.npy",
                    npy_blob(dict_for("<u8", "(1,)"), payload));
        auto err = run_decl(make_ingest_decl("U64", "1", "wide.npy"), src);
        expect(err.has_value(), "2^32 value must fail");
        expect(err.has_value() &&
                   err->message.find("2^32 (4294967296)") !=
                       std::string::npos,
               "2^32 message");
    }
}

void check_mismatch_and_shape(TempDir& dir)
{
    const std::string src = (dir.path / "main.curlee").string();
    write_bytes(dir.path / "four.npy",
                npy_blob(dict_for("<u2", "(4,)"),
                         std::vector<std::uint8_t>(8, 0)));
    {
        auto err = run_decl(make_ingest_decl("U8", "4", "four.npy"), src);
        expect(err.has_value(), "kind mismatch must fail");
        expect(err.has_value() &&
                   err->message.find("element type mismatch") !=
                       std::string::npos,
               "kind mismatch message");
    }
    {
        auto err = run_decl(make_ingest_decl("U16", "8", "four.npy"), src);
        expect(err.has_value(), "shape mismatch must fail");
        expect(err.has_value() &&
                   err->message.find("shape mismatch") != std::string::npos,
               "shape mismatch message");
    }
}

void check_ceilings(TempDir& dir)
{
    const std::string src = (dir.path / "main.curlee").string();
    // Element ceiling: 65537 one-byte elements (payload under the byte cap).
    {
        write_bytes(dir.path / "many.npy",
                    npy_blob(dict_for("|u1", "(65537,)"),
                             std::vector<std::uint8_t>(65537, 0)));
        auto err =
            run_decl(make_ingest_decl("U8", "65537", "many.npy"), src);
        expect(err.has_value(), "element ceiling must fail");
        expect(err.has_value() &&
                   err->message.find("65536-element limit") !=
                       std::string::npos,
               "element ceiling message");
    }
    // Byte ceiling: 600000 payload bytes (element check would also fire,
    // but the payload ceiling reports first).
    {
        write_bytes(dir.path / "huge.npy",
                    npy_blob(dict_for("|u1", "(600000,)"),
                             std::vector<std::uint8_t>(600000, 0)));
        auto err =
            run_decl(make_ingest_decl("U8", "600000", "huge.npy"), src);
        expect(err.has_value(), "byte ceiling must fail");
        expect(err.has_value() &&
                   err->message.find("524288-byte (512 KiB) limit") !=
                       std::string::npos,
               "byte ceiling message");
    }
    // Truncated payload inside the ceilings: declared 8, present 4.
    {
        write_bytes(dir.path / "short.npy",
                    npy_blob(dict_for("|u1", "(8,)"),
                             std::vector<std::uint8_t>(4, 0)));
        auto err = run_decl(make_ingest_decl("U8", "8", "short.npy"), src);
        expect(err.has_value(), "truncated payload must fail");
        expect(err.has_value() &&
                   err->message.find("truncated payload") !=
                       std::string::npos,
               "truncated payload message");
    }
}

} // namespace

int main()
{
    TempDir dir;
    check_non_ingest_is_ignored(dir);
    check_slice_static_rejected(dir);
    check_path_edges(dir);
    check_kind_success_matrix(dir);
    check_u64_domain(dir);
    check_mismatch_and_shape(dir);
    check_ceilings(dir);
    if (g_failures != 0)
    {
        return 1;
    }
    std::cout << "ingest_cov3_tests: all passed\n";
    return 0;
}
