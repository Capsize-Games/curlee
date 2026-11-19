// SPDX-License-Identifier: LicenseRef-Capsize-Proprietary
//
// Fuzz target for the bytecode chunk decoder (decode_chunk).
// Encoded chunks are untrusted input by design (agents exchange
// bundles containing them), so the decoder must be robust against
// arbitrary bytes. A successfully decoded chunk is re-encoded to
// shake out chunk-emitter crashes on the same input.

#include <cstddef>
#include <cstdint>
#include <curlee/vm/chunk_codec.h>
#include <fstream>
#include <iterator>
#include <variant>
#include <vector>

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data,
                                      std::size_t size)
{
    const std::vector<std::uint8_t> input(data, data + size);

    const auto decoded = curlee::vm::decode_chunk(input);
    if (std::holds_alternative<curlee::vm::Chunk>(decoded))
    {
        const auto& chunk = std::get<curlee::vm::Chunk>(decoded);
        (void)curlee::vm::encode_chunk(chunk);
    }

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
