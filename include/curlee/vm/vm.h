// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <cstddef>
#include <curlee/runtime/capabilities.h>
#include <curlee/source/span.h>
#include <curlee/vm/bytecode.h>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

/**
 * @file vm.h
 * @brief VM entrypoints and runtime execution helpers.
 */

namespace curlee::vm
{

struct VmProfile
{
  std::size_t steps = 0;
  std::size_t fuel_limit = 0;
  std::size_t fuel_used = 0;
  std::size_t fuel_remaining = 0;
  std::optional<std::uint64_t> rng_seed;
};

/** @brief Memory budget bounding a single VM run (issue #379).
 *
 * Fuel bounds steps, not memory: a crafted chunk can otherwise OOM the host
 * despite a small fuel limit. Every run enforces one budget covering
 * allocation bytes (arrays, vecs, sets, string growth, admitted host
 * payloads) plus the operand-stack depth and the call-stack depth. The
 * default budget is generous for verified programs (language-level arrays
 * are capped far below it) while stopping crafted-chunk OOMs before any
 * large allocation is attempted.
 */
struct MemoryBudget
{
    static constexpr std::size_t kDefaultMaxBytes = 16 * 1024 * 1024;
    static constexpr std::size_t kDefaultMaxStack = 16384;
    static constexpr std::size_t kDefaultMaxCallDepth = 1024;

    /** @brief Total allocation bytes one run may consume. */
    std::size_t max_bytes = kDefaultMaxBytes;
    /** @brief Maximum operand-stack depth (Value slots). */
    std::size_t max_stack = kDefaultMaxStack;
    /** @brief Maximum call-stack depth (Call frames). */
    std::size_t max_call_depth = kDefaultMaxCallDepth;
};

/** @brief Result of executing a chunk in the VM. */
struct VmResult
{
    bool ok = true;
    Value value = Value::unit_v();
    std::string error;
    std::optional<curlee::source::Span> error_span;
  VmProfile profile;
    std::vector<std::string> command_stream;
    // Text produced by `print` (issue #386): each printed value plus a
    // trailing newline, in execution order, using the same formatting as
    // the hosted runtime (`curlee_print_int/bool/str`). The CLI writes
    // this to stdout so `run` matches a hosted executable.
    std::string stdout_text;
};

/**
 * Build the VM result for an array length observed by the runtime.
 * Keeping the size conversion and its diagnostic together lets the VM and
 * boundary tests exercise the same error path without allocating an
 * impossibly large array.
 */
[[nodiscard]] VmResult array_length_result_for_size(
    std::size_t length, std::optional<curlee::source::Span> span);

struct VmRunOptions
{
    bool use_window_graphics_backend = false;
    /** @brief Memory budget for the run; bounded by default so library
     * callers are never silently unbounded. */
    MemoryBudget memory{};
    // Explicit embedder opt-in for `PythonCall` (issue #386). The
    // opcode stays reachable only when this is true AND the
    // `python.ffi` capability is granted. The CLI never sets it, so
    // `python_ffi` remains v1-forbidden on every CLI path.
    bool allow_python_call = false;
};

/**
 * @brief Simple deterministic virtual machine used by the test harness and
 * runtime.
 */
class VM
{
  public:
    using Capabilities = curlee::runtime::Capabilities;

    /** @brief Run a chunk to completion using default fuel and
     * capabilities. */
    [[nodiscard]] VmResult run(const Chunk& chunk);
    /** @brief Run a chunk with a fuel limit (to bound execution). */
    [[nodiscard]] VmResult run(const Chunk& chunk, std::size_t fuel);

    /** @brief Run with explicit capabilities. */
    [[nodiscard]] VmResult run(const Chunk& chunk,
                               const Capabilities& capabilities);
    /** @brief Run with explicit capabilities and runtime options. */
    [[nodiscard]] VmResult run(const Chunk& chunk,
                               const Capabilities& capabilities,
                               const VmRunOptions& options);
    /** @brief Run with fuel and explicit capabilities. */
    [[nodiscard]] VmResult run(const Chunk& chunk, std::size_t fuel,
                               const Capabilities& capabilities);
    /** @brief Run with fuel, explicit capabilities, and runtime options.
     * The RNG starts from @p rng_seed when set, otherwise from the fixed
     * default seed, so unseeded runs stay byte-identical. */
    [[nodiscard]] VmResult run(const Chunk& chunk, std::size_t fuel,
                               const Capabilities& capabilities,
                               const VmRunOptions& options,
                               std::optional<std::uint64_t> rng_seed = std::nullopt);

    /** @brief Run with fuel, capabilities, and deterministic seeded RNG
     * state. */
    [[nodiscard]] VmResult run(const Chunk& chunk, std::size_t fuel,
                               const Capabilities& capabilities,
                               std::optional<std::uint64_t> rng_seed);
    /** @brief Run with fuel, capabilities, runtime options, and deterministic
     * seeded RNG. */
    [[nodiscard]] VmResult run(const Chunk& chunk, std::size_t fuel,
                               const Capabilities& capabilities,
                               std::optional<std::uint64_t> rng_seed,
                               const VmRunOptions& options);

  private:
    std::vector<Value> stack_;

    bool push(Value value);
    std::optional<Value> pop();
};

} // namespace curlee::vm
