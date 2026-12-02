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

/** @brief Result of executing a chunk in the VM. */
struct VmResult
{
    bool ok = true;
    Value value = Value::unit_v();
    std::string error;
    std::optional<curlee::source::Span> error_span;
  VmProfile profile;
    std::vector<std::string> command_stream;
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
