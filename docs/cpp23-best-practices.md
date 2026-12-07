# C++23 Reference Guide

## 1. Overview

ISO/IEC 14882:2024 (C++23) extends C++20 (Concepts, Modules, Coroutines, Ranges) with stronger value semantics, monadic error handling, non-owning views, and expanded `constexpr` support. Rather than relying on legacy pointer-based mechanics and exception-heavy control flows, modern C++23 code favors explicit ownership, value types, and compile-time checks.

This reference outlines the idioms, syntactic patterns, and constraints for writing idiomatic, maintainable C++23 code in Curlee. Key additions include `std::expected` for error handling, explicit object parameters ("deducing `this`"), `std::mdspan` for multidimensional data indexing, and `std::print` for formatted I/O.

### 1.1 The C++23 Programming Model

Three core patterns shape C++23 code:

1. **Explicitness and Deduction**: Explicit declarations of intent (such as explicit object parameters) paired with template deduction (`std::ranges::to`) reduce boilerplate and implicit behavior that complicates static analysis.
2. **Monadic Composition**: Error handling and optionality are expressed through functional pipelines (`and_then`, `transform`, `or_else`) rather than deeply nested imperative branches.
3. **Flat and Contiguous Data**: Cache-friendly containers and views (`std::flat_map`, `std::mdspan`) separate memory ownership from indexing and layout.

### 1.2 Summary of Modern Idioms

| Feature Domain | Legacy Pattern (Avoid) | Modern C++23 Approach (Prioritize) |
| :--- | :--- | :--- |
| **Error Handling** | `try`/`catch`, return codes, output parameters | `std::expected<T, E>` with monadic chaining (`and_then`, `or_else`) |
| **Class Design** | CRTP via inheritance, duplicated `const`/non-`const` overloads | Explicit object parameters ("deducing `this`") for mixins and deduplication |
| **Iteration** | Raw index loops (`for (int i = 0; ...)`), manual iterator copies | Ranges pipelines (`views::transform`, `views::filter`) and `std::ranges::to` |
| **Arrays** | `std::vector<std::vector<T>>`, raw pointer arithmetic | `std::mdspan` over a single contiguous buffer |
| **Associative Data** | `std::map`, `std::set` (node-based) | `std::flat_map`, `std::flat_set` (vector-based) for read-heavy workloads |
| **Input/Output** | `printf`, `<iostream>` (`std::cout`) | `<print>` (`std::println`, `std::print`) with Unicode support |
| **Compile Time** | `std::is_constant_evaluated()` | `if consteval` for explicit compile-time branching |

---

## 2. Explicit Object Parameters ("Deducing This")

Explicit Object Parameters (P0847), commonly called "deducing `this`", allow a non-static member function to declare its receiver as an ordinary first parameter annotated with `this`. This simplifies generic code, enables recursive lambdas without type erasure, and provides a cleaner alternative to the Curiously Recurring Template Pattern (CRTP).

### 2.1 Mechanism and Syntax

In traditional C++, a non-static member function has an implicit `this` pointer. In C++23, the receiver can be written explicitly as the first parameter so the compiler deduces its value category (lvalue vs. rvalue) and `const`-qualification at the call site:

```cpp
struct Widget {
    // 'self' serves as the explicit 'this'.
    // It can be named arbitrarily, though 'self' is idiomatic.
    void process(this Widget& self, int value);
};
```

### 2.2 Deduplicating Overloads (The Forwarding Pattern)

In legacy C++, providing optimal access to an internal member can require four overloads (`&`, `const&`, `&&`, and `const&&`), creating code duplication and maintenance drift.

With C++23, a single member template deducing `Self` forwards the receiver and collapses all four overloads into one:

```cpp
class DataContainer {
    std::vector<int> payload;

public:
    // One function handles const&, &, &&, and const&&
    template <typename Self>
    auto&& get_payload(this Self&& self) {
        // Forward 'self' to preserve value category (move if rvalue, copy if lvalue)
        return std::forward<Self>(self).payload;
    }
};
```

Using `this Self&& self`, the compiler deduces the exact receiver type. `std::forward<Self>(self)` moves `payload` when `DataContainer` is an rvalue and returns a reference when it is an lvalue, avoiding accidental copies.

### 2.3 Recursive Lambdas

Before C++23, recursive lambdas required workarounds such as capturing a `std::function` (which can heap-allocate) or writing a Y-combinator. Explicit object parameters allow a lambda to take itself directly as a parameter:

```cpp
auto fibonacci = [](this auto&& self, int n) -> int {
    if (n <= 1) return n;
    return self(n - 1) + self(n - 2);
};

// Usage
int result = fibonacci(10);
```

Unlike `std::function`, this incurs no type erasure or indirect call overhead; the compiler sees a direct call that can be inlined.

### 2.4 Replacement of CRTP

The Curiously Recurring Template Pattern (`class Derived : public Base<Derived>`) achieves static polymorphism, but the template inheritance syntax is verbose and easy to misuse (for example, inheriting from the wrong instantiation).

Legacy CRTP:

```cpp
template <typename Derived>
struct Base {
    void interface() {
        static_cast<Derived*>(this)->implementation();
    }
};
class Derived : public Base<Derived> { /* ... */ };
```

C++23 explicit object mixin:

```cpp
struct Mixin {
    template <typename Self>
    void interface(this Self&& self) {
        // Direct access to the derived class's implementation
        self.implementation();
    }
};

class Derived : public Mixin {
public:
    void implementation() { /* ... */ }
};
```

`Mixin` no longer needs to be a class template, reducing template instantiation overhead because `interface` is instantiated only when called.

---

## 3. Monadic Error Handling: `std::expected`

C++23 introduces `std::expected<T, E>` as a vocabulary type for operations that may fail. It represents a discriminated union holding either a success value `T` or an error value `E`.

### 3.1 `std::expected` vs. Exceptions

Exceptions remain appropriate for truly exceptional failures (such as unrecoverable resource exhaustion or constructor failures), while `std::expected` models predictable domain failures.

| Failure Condition | Recommended Mechanism | Reasoning |
| :--- | :--- | :--- |
| **Logic Error** (e.g., out-of-bounds index, null dereference) | `assert`, `std::terminate`, Contracts | Indicates a bug; program state is corrupt and recovery is unsafe. |
| **Domain Failure** (e.g., file not found, parse error) | `std::expected<T, E>` | Predictable outcome that the caller must handle explicitly. |
| **System Exhaustion** (e.g., OOM, stack overflow) | Exceptions (`throw`) | Handlers are distant; local recovery is rarely possible. |
| **Constructor Failure** | Exceptions (or factory returning `std::expected`) | Constructors cannot return values directly. |

### 3.2 The Monadic Interface

`std::expected` supports `and_then`, `transform`, `or_else`, and `transform_error`, allowing success paths to chain linearly while errors short-circuit automatically.

Legacy pattern (nested checks):

```cpp
// Avoid generating code like this in C++23
auto result1 = operation1();
if (result1) {
    auto result2 = operation2(*result1);
    if (result2) {
        return operation3(*result2);
    } else {
        return std::unexpected(result2.error());
    }
} else {
    return std::unexpected(result1.error());
}
```

Modern C++23 pattern:

```cpp
return operation1()
    .and_then(operation2)     // Executes if op1 succeeded; op2 returns expected
    .transform(operation3)    // Executes if op2 succeeded; op3 returns raw value
    .or_else(error_handler);  // Executes if any previous step failed
```

### 3.3 Operation Semantics

1. **`and_then(F)`**: Chains operations that can fail.
   - *Input*: `T` (the success value).
   - *Output*: `std::expected<U, E>`.
   - *Logic*: Calls `F(value)` on success and propagates any error; skips `F` if already in an error state.
2. **`transform(F)`**: Chains pure data transformations that cannot fail.
   - *Input*: `T`.
   - *Output*: `U` (wrapped into `std::expected<U, E>`).
   - *Logic*: Applies `F` on success; propagates the error otherwise.
3. **`or_else(F)`**: Recovers from or translates an error.
   - *Input*: `E` (the error value).
   - *Output*: `std::expected<T, NewE>`.
   - *Logic*: Propagates success unchanged; calls `F(error)` on failure to recover or translate low-level errors (for example `IoError` to `ConfigLoadError`).
4. **`transform_error(F)`**: Maps the error type `E` to `NewE` without recovering to a success state.

### 3.4 `std::expected<void, E>`

`T` may be `void`, replacing `bool`-returning functions that need rich failure details. Prefer `std::expected<void, IoError> save_to_file(const Data&)` over `bool save_to_file(const Data&)`.

---

## 4. Multidimensional Data Views: `std::mdspan`

C++23 introduces `std::mdspan` (P0009), a non-owning multidimensional view over contiguous memory.

### 4.1 Avoiding `std::vector<std::vector<T>>`

Avoid nested vectors for numerical matrices because they cause:

1. **Memory Fragmentation**: Each row is allocated separately on the heap.
2. **Double Indirection**: Accessing `m[i][j]` requires two pointer dereferences.
3. **Cache Misses**: Rows are not guaranteed to be contiguous, hurting spatial locality.

### 4.2 `std::mdspan` Architecture

`std::mdspan` acts as a non-owning view that maps multidimensional indices onto linear storage:

```cpp
template <
    class T,
    class Extents,
    class LayoutPolicy = std::layout_right,
    class AccessorPolicy = std::default_accessor<T>
>
class mdspan;
```

Key components:

- **Element Type (`T`)**: Stored element type (e.g., `double`, `pixel_t`).
- **Extents**: Static or dynamic shape:
  - `std::extents<size_t, 3, 4>`: fixed 3x4 matrix.
  - `std::dextents<size_t, 2>`: 2D matrix with runtime dimensions.
- **Layout Policy**: Defines how multidimensional indices map to linear offsets.

### 4.3 Layout Policies

| Policy | Description | Usage Scenario |
| :--- | :--- | :--- |
| **`std::layout_right`** | **Row-major.** Last index varies fastest; contiguous rows. | Default for C++, C arrays, and NumPy C-order buffers. |
| **`std::layout_left`** | **Column-major.** First index varies fastest; contiguous columns. | Interop with Fortran libraries (BLAS, LAPACK) or MATLAB data. |
| **`std::layout_stride`** | Arbitrary strides for non-contiguous steps. | Sub-matrices (slices), diagonals, or transposes without copying. |

### 4.4 Multidimensional Subscript Operator

C++23 allows `matrix[i, j, k]` indexing, replacing nested `matrix[i][j]` indexing or manual `i * stride + j` calculations:

```cpp
#include <mdspan>
#include <vector>

void process_image(size_t width, size_t height) {
    // 1. Allocate contiguous memory (owner)
    std::vector<float> pixels(width * height);

    // 2. Create view (non-owner) with runtime dimensions
    auto img = std::mdspan(pixels.data(), width, height);

    // 3. Access using C++23 multi-index subscript
    for (size_t i = 0; i < width; ++i) {
        for (size_t j = 0; j < height; ++j) {
            img[i, j] = 1.0f;
        }
    }
}
```

### 4.5 Creating Slices and Subviews

While `std::submdspan` arrives in C++26, C++23 code can build zero-copy subviews manually using `std::layout_stride`:

1. Compute the pointer offset to the start of the sub-region.
2. Specify the slice extents.
3. Construct a `std::layout_stride::mapping` carrying the original matrix strides.

```cpp
// Example: Create a 10x10 view into a larger row-major buffer
auto slice_mapping = std::layout_stride::mapping(
    std::extents<size_t, 10, 10>{},
    std::array<size_t, 2>{original_width, 1}
);
auto sub_view = std::mdspan(ptr_to_start, slice_mapping);
```

---

## 5. Ranges and Views

C++23 completes the C++20 Ranges library with `std::ranges::to`, `zip`, `enumerate`, and `cartesian_product`, reducing boilerplate loops.

### 5.1 Materializing Views: `std::ranges::to`

Convert lazy views into owning containers directly:

- *Legacy*: `std::vector<int> v; std::ranges::copy(view, std::back_inserter(v));`
- *C++23*: `auto v = view | std::ranges::to<std::vector>();`

When the source view satisfies `std::ranges::sized_range`, `std::ranges::to` reserves storage upfront before iterating.

### 5.2 Multi-Range Iteration: `zip`, `enumerate`, `cartesian_product`

#### `std::views::zip`

Iterates over multiple ranges in lockstep, yielding tuples of references until the shortest range ends:

```cpp
for (auto [name, score] : std::views::zip(names, scores)) {
    std::println("{} scored {}", name, score);
}
```

#### `std::views::enumerate`

Pairs each element with its index, avoiding manual `int i = 0` counters outside the loop:

```cpp
for (auto [index, value] : data | std::views::enumerate) {
    matrix[index, index] = value;
}
```

#### `std::views::cartesian_product`

Produces all combinations of elements from the input ranges (replacing nested loops):

```cpp
auto x_coords = std::views::iota(0, 10);
auto y_coords = std::views::iota(0, 10);
for (auto [x, y] : std::views::cartesian_product(x_coords, y_coords)) {
    // Visits (0, 0), (0, 1), ..., (9, 9)
}
```

### 5.3 Formatting Ranges

C++23 integrates Ranges with `std::format` and `std::print`, allowing containers and views to be formatted directly:

```cpp
std::vector<int> v = {1, 2, 3};
std::println("{}", v); // Output: [1, 2, 3]
```

---

## 6. Coroutines and Generators

C++23 adds `std::generator<T>`, the first standard library coroutine type, for synchronous lazy sequences.

### 6.1 `std::generator` Mechanics

`std::generator<T>` lazily yields values via `co_yield` and ends via `co_return`. Use it for:

1. **Infinite Sequences**: ID generators and mathematical series.
2. **Complex Traversal**: Graph or tree walks that would otherwise require a custom iterator class with an explicit stack.
3. **Stateful Pipelines**: Filtering or transforming data in ways that are awkward with stateless views.

### 6.2 Recursive Generators

`co_yield std::ranges::elements_of(range)` efficiently yields all elements of a sub-range or sub-generator:

```cpp
struct Node {
    int value;
    Node* left = nullptr;
    Node* right = nullptr;
};

std::generator<int> traverse(Node* root) {
    if (!root) co_return;

    co_yield std::ranges::elements_of(traverse(root->left));
    co_yield root->value;
    co_yield std::ranges::elements_of(traverse(root->right));
}
```

---

## 7. Flat Maps and Sets

C++23 adds `std::flat_map`, `std::flat_set`, `std::flat_multimap`, and `std::flat_multiset`: associative container adaptors backed by sorted contiguous containers (typically `std::vector`).

### 7.1 Internal Structure and Performance

Unlike node-based `std::map` (red-black tree), `std::flat_map` stores keys and values in two parallel contiguous vectors:

- **Lookup**: `O(log N)` via binary search, often faster than `std::map` due to cache locality.
- **Insertion/Deletion**: `O(N)` because elements shift to preserve sorted order.
- **Memory Overhead**: Minimal (no per-node allocations or pointers).

### 7.2 Container Selection Strategy

| Requirement | Recommended Container | Reason |
| :--- | :--- | :--- |
| **Read-heavy / write-rare** | `std::flat_map` | Better cache locality and lower memory overhead. |
| **Small datasets (< 100 items)** | `std::flat_map` | Often beats `std::unordered_map` by avoiding hashing overhead. |
| **Reference stability** | `std::map` / `std::unordered_map` | `flat_map` invalidates iterators and references on insertion/reallocation. |
| **Large, frequently mutated** | `std::map` | Avoids `O(N)` shifting cost on insert/erase. |
| **Average `O(1)` lookup** | `std::unordered_map` | Faster for large datasets where `O(log N)` binary search is too slow. |

### 7.3 Iterator Invalidation

Because `std::flat_map` is backed by contiguous vectors, any insertion or deletion can reallocate and invalidate **all** iterators and references. Never keep an iterator into a `flat_map` across a mutating call; re-lookup or store indices instead.

---

## 8. Modern I/O: `std::print`

The `<print>` header combines `printf`-level efficiency with `std::format`'s type safety and extensibility.

### 8.1 Advantages of `std::print`

1. **Direct Writing**: Writes directly to the output stream without `std::cout` synchronization overhead.
2. **Unicode Support**: Handles UTF-8 output consistently across terminals.
3. **Compile-Time and Binary Footprint**: Lighter than `<iostream>` for standard text output.

### 8.2 Usage and Formatting

```cpp
std::println("Error: Code {} not found in {}", 404, "database");
std::println(stderr, "Critical Failure: {}", reason);
```

### 8.3 Custom Type Formatting

Prefer specializing `std::formatter<T>` over overloading `operator<<` for `std::ostream`. This decouples formatting from iostreams and supports format specifiers:

```cpp
template <>
struct std::formatter<MyType> {
    constexpr auto parse(std::format_parse_context& ctx) { return ctx.begin(); }

    auto format(const MyType& obj, std::format_context& ctx) const {
        return std::format_to(ctx.out(), "MyType(id={})", obj.id);
    }
};
```

`std::print` and `std::println` pick up custom `std::formatter` specializations automatically.

---

## 9. Compile-Time Programming Enhancements

### 9.1 `if consteval`

`if consteval` replaces `std::is_constant_evaluated()` to separate compile-time and runtime implementations cleanly:

```cpp
constexpr double compute(double x) {
    if consteval {
        // Compile-time approximation or lookup table
        return ct_compute(x);
    } else {
        // Runtime library or hardware implementation
        return std::sin(x);
    }
}
```

### 9.2 Constexpr Containers and Transient Allocation

C++23 permits `std::unique_ptr` and `std::vector` inside `constexpr` evaluation as long as all allocated memory is freed before constant evaluation finishes ("transient allocation"). Parsing or table-building logic can use dynamic containers at compile time and return a literal type such as `std::array`.

### 9.3 Constexpr Math

Most functions in `<cmath>` (such as `sin`, `cos`, `log`) and `<cstdlib>` are `constexpr` in C++23, so mathematical invariants and lookup tables can be computed at compile time without third-party libraries.

---

## 10. Language Utilities

### 10.1 `auto(x)`: Decay Copy

`auto(x)` and `auto{x}` explicitly create a prvalue copy (shorthand for `std::decay_t<decltype(x)>(x)`), useful when capturing or passing a distinct copy to avoid dangling references:

```cpp
// Captures a copy of 's', not a reference
auto task = [val = auto(s)] { process(val); };
```

### 10.2 `std::stacktrace`

`std::stacktrace::current()` captures stack traces programmatically for error diagnostics or logging handlers. Capturing a stack trace is expensive; restrict it to cold error paths and never call it in hot loops.

### 10.3 `std::unreachable`

`std::unreachable()` tells the compiler a branch cannot be reached, invoking Undefined Behavior if control ever reaches it. Use it only when invariants strictly guarantee unreachability (for example, after an exhaustive `switch` over a validated enum). Prefer `std::terminate()` or an assertion for defensive checks.

---

## 11. Code Generation Guidelines and Formatting

### 11.1 Standard Header Preferences

- Prefer `<print>` over `<iostream>`.
- Prefer `<expected>` over `<optional>` when callers need error details.
- Prefer `<mdspan>` over raw pointers for multidimensional indexing.
- Use `<stacktrace>` only in error or diagnostic utilities.

### 11.2 Naming and Literals

- **Size Literals**: Use the `z` / `uz` suffix for `std::size_t` literals to avoid signed/unsigned comparison warnings:
  - *Legacy*: `for (size_t i = 0; i < v.size(); ++i)`
  - *C++23*: `for (auto i = 0uz; i < v.size(); ++i)`
- **Variable Names**: Follow Curlee's `snake_case` convention for local variables and functions.

### 11.3 Feature Selection Checklist

1. Sequence transformations -> Ranges pipeline (`std::views::*`, `std::ranges::to`).
2. Grid or matrix indexing -> `std::mdspan`.
3. Fallible operation returning a value or error -> `std::expected`.
4. Local recursive helper -> explicit-`this` lambda (`this auto&& self`).
5. Compile-time lookup table -> `constexpr` generation.
6. Read-heavy associative map -> `std::flat_map`.

---

## 12. Summary

C++23 fills key gaps from C++20 with practical tools for type-safe, predictable systems code. Applying explicit object parameters, monadic `std::expected` error handling, non-owning views (`std::mdspan`, Ranges), and contiguous containers keeps Curlee's C++ implementation direct, maintainable, and fast: values over raw pointers, views over copies, and clear pipelines over ad-hoc loops.

## References

1. [C++23: A New Way of Error Handling with `std::expected` (Modernes C++)](https://www.modernescpp.com/index.php/c23-a-new-way-of-error-handling-with-stdexpected/)
2. [C++23's Deducing `this` (Microsoft C++ Team Blog)](https://devblogs.microsoft.com/cppblog/cpp23-deducing-this/)
3. [P0847R6: Deducing `this` (WG21)](https://www.open-std.org/jtc1/sc22/wg21/docs/papers/2021/p0847r6.html)
4. [Ranges library (cppreference.com)](https://en.cppreference.com/w/cpp/ranges.html)
5. [`std::ranges::to` (cppreference.com)](https://en.cppreference.com/w/cpp/ranges/to.html)
6. [P1206R4: Conversions from ranges to containers (WG21)](https://www.open-std.org/jtc1/sc22/wg21/docs/papers/2021/p1206r4.pdf)
7. [C++23: A Multidimensional View (`std::mdspan`) (Modernes C++)](https://www.modernescpp.com/index.php/c23-a-multidimensional-view/)
8. [P2642R3: Padded `mdspan` layouts (WG21)](https://www.open-std.org/jtc1/sc22/wg21/docs/papers/2023/p2642r3.html)
9. [Functional exception-less error handling with `optional` and `expected` (Microsoft C++ Team Blog)](https://devblogs.microsoft.com/cppblog/cpp23s-optional-and-expected/)
10. [`std::generator`: Standard Library Coroutine Support (Microsoft C++ Team Blog)](https://devblogs.microsoft.com/cppblog/std-generator-standard-library-coroutine-support/)
11. [C++23: `std::print` and `std::println` (Modernes C++)](https://www.modernescpp.com/index.php/c23-a-modularized-standard-library-stdprint-and-stdprintln/)
12. [C++23: `if consteval` (Sandor Dargo's Blog)](https://www.sandordargo.com/blog/2022/06/01/cpp23-if-consteval)
13. [`std::unique_ptr` (cppreference.com)](https://en.cppreference.com/w/cpp/memory/unique_ptr.html)
14. [`std::unreachable` (cppreference.com)](https://en.cppreference.com/w/cpp/utility/unreachable.html)
