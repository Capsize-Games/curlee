// SPDX-License-Identifier: LicenseRef-Capsize-Proprietary
//
// Fuzz target for the bytecode emitter (emit_bytecode): arbitrary
// source text is lexed, parsed and emitted. The emitter consumes
// untrusted program text on the agent path, so it must handle every
// accepted-or-rejected shape without crashing.

#include <cstddef>
#include <cstdint>
#include <curlee/compiler/emitter.h>
#include <curlee/lexer/lexer.h>
#include <curlee/parser/parser.h>
#include <fstream>
#include <iterator>
#include <string>
#include <variant>
#include <vector>

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data,
                                      std::size_t size)
{
    const std::string input(reinterpret_cast<const char*>(data), size);

    const auto lexed = curlee::lexer::lex(input);
    if (std::holds_alternative<curlee::diag::Diagnostic>(lexed))
    {
        return 0;
    }

    const auto& tokens = std::get<std::vector<curlee::lexer::Token>>(lexed);
    const auto parsed = curlee::parser::parse(tokens);
    if (std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(parsed))
    {
        return 0;
    }

    const auto& program = std::get<curlee::parser::Program>(parsed);
    (void)curlee::compiler::emit_bytecode(program);

    return 0;
}

#ifdef CURLEE_FUZZER_STANDALONE
int main(int argc, char** argv)
{
    if (argc != 2)
    {
        return 2;
    }

    std::ifstream in(argv[1], std::ios::binary);
    if (!in)
    {
        return 2;
    }

    const std::vector<char> bytes((std::istreambuf_iterator<char>(in)),
                                  std::istreambuf_iterator<char>());
    const auto* raw = reinterpret_cast<const std::uint8_t*>(bytes.data());
    return LLVMFuzzerTestOneInput(raw, bytes.size());
}
#endif
