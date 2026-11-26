# Goose Lib (v1.0)

**Goose Lib** is a lightweight, high-performance C++17 bump-pointer memory arena allocator designed for hot loops, temporary tensor/array scratchpads, and high-frequency allocations.

Instead of calling the OS allocator on every `new` inside a loop, Goose allocates 4 MB memory blocks once, bumps an internal pointer forward in nanoseconds, and wipes the entire arena instantly with `reset()`.

---

## Performance & Verification

* **8.32x Throughput Speedup:** Benchmarked at **8.32x faster** than standard C++ `new`/`delete` in a 50-million-allocation throughput test compiled with `-O2` *(exact results vary by CPU and compiler)*.
* **6-Part Test Suite Verified:** Passes cleanly in both **Release** (`-O2`) and **Debug** (`-DGOOSE_DEBUG -fsanitize=undefined`) builds.

---

## Architecture & Safeguards

* **Bump-Pointer Arena Allocation:** Allocates in **4 MB default blocks** to eliminate per-allocation OS overhead and heap fragmentation.
* **Oversized Block Handling:** Automatically handles single allocations larger than 4 MB (such as 8 MB+ tensors) without leaks.
* **64-Byte SIMD Alignment:** All allocations are aligned to 64-byte boundaries, ready for **AVX2 / AVX-512** vectorization and cache-line efficiency.
* **Cross-Thread Safety:** Includes a global registry fallback so cross-thread `delete` calls remain safe.
* **Built-In Terminal Manual:** Call `goose_help;` directly in C++ to print command usage in the terminal.

---

## Command Reference

All functions live in `namespace goose`. Include `"goose.h"` and use `using namespace goose;` for the short interface:

| Command | Underlying Call | What It Does |
| :--- | :--- | :--- |
| `goose_on;` | `goose::enable()` | Activates the Goose arena allocator for temporary allocations. |
| `reset();` | `goose::reset()` | Instantly wipes all temporary arena memory (pointer reset) for the next loop iteration. |
| `goose_off;` | `goose::disable()` | Deactivates Goose and releases all arena blocks back to the OS. |
| `used()` | `goose::used()` | Returns the exact number of bytes currently allocated inside the active Goose arena. |
| `goose_help;` | Built-in manual | Prints the quick-reference usage guide directly to the terminal. |

---

## Quick Start Example

```cpp
#include <iostream>
#include <cstdint>
#include "goose.h"

using namespace std;
using namespace goose;

int main() {
    // 1. Allocate permanent data BEFORE goose_on; so reset() never wipes it
    float* weights = new float[1000];
    weights[0] = 2.5f;
    float final_outputs[3];

    goose_on; // 2. Activate Goose (4 MB blocks, 64-byte SIMD aligned)

    for (int round = 0; round < 3; round++) {
        // Allocate an 8 MB temporary tensor (oversized block handled safely)
        float* big_tensor = new float[2000000];
        big_tensor[0] = weights[0] * (round + 1);

        // Verify 64-byte SIMD alignment (prints 1 for true)
        bool is_aligned = (reinterpret_cast<uintptr_t>(big_tensor) % 64 == 0);

        // Save needed results into permanent memory before wiping
        final_outputs[round] = big_tensor[0];

        cout << "Round " << round
             << " | Aligned: " << is_aligned
             << " | RAM in Goose: " << used() << " bytes\n";

        reset(); // 3. Instantly wipe all temporary memory for the next round
    }

    goose_off; // 4. Free all arena blocks back to the OS

    cout << "RAM after goose_off: " << used() << " bytes\n";
    cout << "Saved Round 2 output: " << final_outputs[2] << "\n";

    delete[] weights; // Free permanent memory normally
    return 0;
}
```

---

## How to Compile

You must compile and link **`goose.cpp`** alongside your own source file with C++17 and POSIX threads enabled (`-std=c++17 -pthread`). Compiling only your main file without `goose.cpp` will cause `undefined reference` linker errors.

### Release Build (Maximum Speed)
```bash
g++ -std=c++17 -O2 -Wall -Wextra -pthread main.cpp goose.cpp -o app
./app
```

### Debug Build (With Undefined Behavior Sanitizer)
```bash
g++ -std=c++17 -g3 -DGOOSE_DEBUG -fsanitize=undefined -Wall -Wextra -pthread main.cpp goose.cpp -o app_debug
./app_debug
```

---

## Strict Usage Rules & Limitations

Because Goose trades automatic C++ cleanup for raw speed, follow these rules strictly to prevent crashes or memory leaks:

1. **No Destructors on `reset()`:** Calling `reset()` rewinds the arena pointer and wipes raw bytes without running C++ destructors.
2. **POD / Raw Arrays Only Inside `goose_on;`:** Use Goose strictly for temporary primitive arrays (`float`, `int`, `uint8_t`) and plain structs inside loops.
3. **Keep STL Containers Outside `goose_on;`:** Do **not** allocate or resize `std::vector`, `std::string`, `std::map`, or other heap-owning STL objects while Goose is active.
4. **Separate Permanent Data:** Allocate long-lived data (such as neural network weights or output buffers) *before* `goose_on;`, and copy out any values you need before calling `reset()`.

---

## Project Files

* `goose.h` — Public API header (`goose_on`, `reset()`, `goose_off`, `used()`, `goose_help`).
* `goose.cpp` — Core bump-pointer arena, 64-byte alignment, oversized block allocator, and thread-safe registry.
* `main.cpp` — Verification test suite and usage examples.
