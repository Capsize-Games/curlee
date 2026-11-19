// SPDX-License-Identifier: LicenseRef-Capsize-Proprietary
//
// Fuzz target for the VM executor: arbitrary bytes are decoded as
// a chunk and, on success, executed with a small fuel budget and
// no capabilities. The VM parses/executes untrusted input in the
// agent-bundle vision, so it must be robust against hostile chunks.

#include <cstddef>
#include <cstdint>
#include <curlee/vm/chunk_codec.h>
#include <curlee/vm/vm.h>
#include <fstream>
#include <iterator>
#include <variant>
#include <vector>

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data,
                                      std::size_t size)
{
    const std::vector<std::uint8_t> input(data, data + size);

    const auto decoded = curlee::vm::decode_chunk(input);
    if (!std::holds_alternative<curlee::vm::Chunk>(decoded))
    {
        return 0;
    }

    const auto& chunk = std::get<curlee::vm::Chunk>(decoded);
    curlee::vm::VM machine;
    // A small fuel budget bounds execution; empty capabilities deny
    // every host interaction so fuzzing has no side effects.
    constexpr std::size_t kFuel = 256;
    const curlee::vm::VM::Capabilities caps;
    (void)machine.run(chunk, kFuel, caps);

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
