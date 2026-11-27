// SPDX-License-Identifier: Apache-2.0
#include <algorithm>
#include <cstdint>
#include <curlee/compiler/emitter.h>
#include <curlee/interop/npy_reader.h>
#include <curlee/lexer/lexer.h>
#include <curlee/parser/parser.h>
#include <curlee/types/type_check.h>
#include <curlee/verification/checker.h>
#include <curlee/vm/chunk_codec.h>
#include <curlee/vm/vm.h>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <string>
#include <variant>
#include <vector>

namespace
{

std::vector<std::filesystem::path> collect_files(const std::filesystem::path& dir)
{
    std::vector<std::filesystem::path> files;
    if (!std::filesystem::exists(dir))
    {
        return files;
    }

    for (const auto& entry : std::filesystem::recursive_directory_iterator(dir))
    {
        if (entry.is_regular_file())
        {
            files.push_back(entry.path());
        }
    }

    std::sort(files.begin(), files.end());
    return files;
}

std::vector<std::uint8_t> read_all_bytes(const std::filesystem::path& path)
{
    std::ifstream in(path, std::ios::binary);
    if (!in)
    {
        return {};
    }

    const std::vector<char> bytes((std::istreambuf_iterator<char>(in)),
                                  std::istreambuf_iterator<char>());
    return std::vector<std::uint8_t>(bytes.begin(), bytes.end());
}

void run_lexer_fixture(const std::filesystem::path& path)
{
    const auto bytes = read_all_bytes(path);
    const std::string input(reinterpret_cast<const char*>(bytes.data()), bytes.size());
    (void)curlee::lexer::lex(input);
}

void run_parser_fixture(const std::filesystem::path& path)
{
    const auto bytes = read_all_bytes(path);
    const std::string input(reinterpret_cast<const char*>(bytes.data()), bytes.size());

    const auto lexed = curlee::lexer::lex(input);
    if (std::holds_alternative<curlee::diag::Diagnostic>(lexed))
    {
        return;
    }

    const auto& tokens = std::get<std::vector<curlee::lexer::Token>>(lexed);
    (void)curlee::parser::parse(tokens);
}

void run_verification_fixture(const std::filesystem::path& path)
{
    const auto bytes = read_all_bytes(path);
    const std::string input(reinterpret_cast<const char*>(bytes.data()), bytes.size());

    const auto lexed = curlee::lexer::lex(input);
    if (std::holds_alternative<curlee::diag::Diagnostic>(lexed))
    {
        return;
    }

    const auto& tokens = std::get<std::vector<curlee::lexer::Token>>(lexed);
    const auto parsed = curlee::parser::parse(tokens);
    if (std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(parsed))
    {
        return;
    }

    const auto& program = std::get<curlee::parser::Program>(parsed);
    const auto typed = curlee::types::type_check(program);
    if (std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(typed))
    {
        return;
    }

    const auto& type_info = std::get<curlee::types::TypeInfo>(typed);
    (void)curlee::verification::verify(program, type_info);
}

// Constant-array ingestion (issue #311): the `.npy` reader is the untrusted
// input parser (the same category as the bundle parser), so every byte string
// must be handled without crashing — accepted or rejected, never partially
// ingested and never read out of bounds.
void run_ingest_fixture(const std::filesystem::path& path)
{
    const auto bytes = read_all_bytes(path);
    const auto header = curlee::interop::parse_npy_header(bytes);
    if (!header.has_value())
    {
        return;
    }
    (void)curlee::interop::verify_npy_payload_size(bytes, *header);
    (void)curlee::interop::read_npy_elements(bytes, *header);
}

// Bytecode chunk decoder (issue #246): encoded chunks are untrusted
// input, so every byte string must decode-or-reject without
// crashing; a successful decode is re-encoded to cover the chunk
// emitter on the same bytes.
void run_chunk_codec_fixture(const std::filesystem::path& path)
{
    const auto bytes = read_all_bytes(path);
    const auto decoded = curlee::vm::decode_chunk(bytes);
    if (!std::holds_alternative<curlee::vm::Chunk>(decoded))
    {
        return;
    }

    const auto& chunk = std::get<curlee::vm::Chunk>(decoded);
    (void)curlee::vm::encode_chunk(chunk);
}

// Bytecode emitter (issue #246): arbitrary source text must
// lex/parse/emit-or-reject without crashing.
void run_emitter_fixture(const std::filesystem::path& path)
{
    const auto bytes = read_all_bytes(path);
    const std::string input(reinterpret_cast<const char*>(bytes.data()),
                            bytes.size());

    const auto lexed = curlee::lexer::lex(input);
    if (std::holds_alternative<curlee::diag::Diagnostic>(lexed))
    {
        return;
    }

    const auto& tokens = std::get<std::vector<curlee::lexer::Token>>(lexed);
    const auto parsed = curlee::parser::parse(tokens);
    if (std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(parsed))
    {
        return;
    }

    const auto& program = std::get<curlee::parser::Program>(parsed);
    (void)curlee::compiler::emit_bytecode(program);
}

void run_vm_fixture(const std::filesystem::path& path)
{
    const auto bytes = read_all_bytes(path);
    const std::string input(reinterpret_cast<const char*>(bytes.data()), bytes.size());

    const auto lexed = curlee::lexer::lex(input);
    if (std::holds_alternative<curlee::diag::Diagnostic>(lexed))
    {
        return;
    }

    const auto& tokens = std::get<std::vector<curlee::lexer::Token>>(lexed);
    const auto parsed = curlee::parser::parse(tokens);
    if (std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(parsed))
    {
        return;
    }

    const auto& program = std::get<curlee::parser::Program>(parsed);
    const auto emitted = curlee::compiler::emit_bytecode(program);
    if (std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(emitted))
    {
        return;
    }

    const auto& chunk = std::get<curlee::vm::Chunk>(emitted);
    curlee::vm::VM machine;
    curlee::vm::VM::Capabilities caps;
    caps.insert("io.stdout");
    (void)machine.run(chunk, 256, caps);
}

} // namespace

// Anti-vacuous guard: an empty or missing fixture category must fail
// loudly instead of passing while exercising nothing.
static void require_categories_nonempty(
    const std::filesystem::path& root,
    const std::vector<std::filesystem::path>& lexer_files,
    const std::vector<std::filesystem::path>& parser_files,
    const std::vector<std::filesystem::path>& verification_files,
    const std::vector<std::filesystem::path>& vm_files,
    const std::vector<std::filesystem::path>& ingest_files,
    const std::vector<std::filesystem::path>& chunk_codec_files,
    const std::vector<std::filesystem::path>& emitter_files)
{
    for (const auto& [name, files] :
         {std::pair{"lexer", lexer_files}, std::pair{"parser", parser_files},
          std::pair{"verification", verification_files},
          std::pair{"vm", vm_files}, std::pair{"ingest", ingest_files},
          std::pair{"chunk_codec", chunk_codec_files},
          std::pair{"emitter", emitter_files}})
    {
        if (files.empty())
        {
            std::cerr << "FAIL: no fuzz regression fixtures in "
                      << (root / name) << "\n";
            std::exit(1);
        }
    }
}

int main(int argc, char** argv)
{
    if (argc != 2)
    {
        std::cerr << "usage: " << argv[0] << " <tests/fuzz_regressions/>\n";
        return 2;
    }

    const std::filesystem::path root(argv[1]);

    const auto lexer_files = collect_files(root / "lexer");
    const auto parser_files = collect_files(root / "parser");
    const auto verification_files = collect_files(root / "verification");
    const auto vm_files = collect_files(root / "vm");
    const auto ingest_files = collect_files(root / "ingest");
    const auto chunk_codec_files = collect_files(root / "chunk_codec");
    const auto emitter_files = collect_files(root / "emitter");

    require_categories_nonempty(root, lexer_files, parser_files,
                                verification_files, vm_files, ingest_files,
                                chunk_codec_files, emitter_files);

    for (const auto& path : lexer_files)
    {
        run_lexer_fixture(path);
    }

    for (const auto& path : parser_files)
    {
        run_parser_fixture(path);
    }

    for (const auto& path : verification_files)
    {
        run_verification_fixture(path);
    }

    for (const auto& path : vm_files)
    {
        run_vm_fixture(path);
    }

    for (const auto& path : ingest_files)
    {
        run_ingest_fixture(path);
    }

    for (const auto& path : chunk_codec_files)
    {
        run_chunk_codec_fixture(path);
    }

    for (const auto& path : emitter_files)
    {
        run_emitter_fixture(path);
    }

    return 0;
}
