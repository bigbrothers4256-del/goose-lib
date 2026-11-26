#include <cassert>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <iostream>
#include <thread>
#include "goose.h"

using namespace std;
using namespace goose;

struct alignas(64) SimdVec64 {
    float lanes[16];
};

struct Item {
    int id;
    double value;
};

static bool is_aligned_64(const void* ptr) {
    return (reinterpret_cast<uintptr_t>(ptr) % 64) == 0;
}

static float forward_pass(int pass_idx) {
    float* hidden = new float[4096];
    float sum = 0.0f;
    for (int i = 0; i < 4096; ++i) {
        const float pre = static_cast<float>((i % 17) - 8) * 0.25f +
                          static_cast<float>(pass_idx) * 0.01f;
        hidden[i] = (pre > 0.0f) ? pre : 0.0f;  // ReLU
        sum += hidden[i];
    }
    return sum;
}

int main() {
    goose_help;

    volatile double sink = 0.0;

    // 1. Permanent vs. Temporary Memory
    float* weights = new float[1024];
    for (int i = 0; i < 1024; ++i) {
        weights[i] = static_cast<float>(i) * 0.5f;
    }

    goose_on;
    for (int r = 0; r < 5; ++r) {
        float* tmp = new float[2048];
        tmp[0] = static_cast<float>(r + 1);
        tmp[2047] = static_cast<float>(r + 2);
        sink = sink + tmp[0] + tmp[2047];
        assert(used() >= 2048 * sizeof(float));
        reset();
        assert(used() == 0);
    }
    goose_off;

    for (int i = 0; i < 1024; ++i) {
        assert(weights[i] == static_cast<float>(i) * 0.5f);
    }
    delete[] weights;
    cout << "[PASS] Test 1: Permanent vs. Temporary Memory\n";

    // 2. 64-Byte SIMD Alignment
    goose_on;
    char* c_arr = new char[7];
    int* i_arr = new int[13];
    float* f_arr = new float[257];
    SimdVec64* simd_obj = new SimdVec64();

    assert(is_aligned_64(c_arr));
    assert(is_aligned_64(i_arr));
    assert(is_aligned_64(f_arr));
    assert(is_aligned_64(simd_obj));

    c_arr[0] = 'g';
    i_arr[0] = 42;
    f_arr[0] = 3.5f;
    simd_obj->lanes[0] = 1.25f;
    sink = sink + c_arr[0] + i_arr[0] + f_arr[0] + simd_obj->lanes[0];
    goose_off;
    assert(used() == 0);
    cout << "[PASS] Test 2: 64-Byte SIMD Alignment\n";

    // 3. Oversized 8 MB AI Tensor & Trimming
    goose_on;
    float* tensor = new float[2000000];
    assert(is_aligned_64(tensor));
    tensor[0] = 1.0f;
    tensor[1999999] = 2.0f;
    sink = sink + tensor[0] + tensor[1999999];
    assert(used() >= 8000000);
    goose_off;
    assert(used() == 0);
    cout << "[PASS] Test 3: Oversized 8 MB AI Tensor & Trimming\n";

    // 4. Neural Network Forward-Pass Simulation
    goose_on;
    for (int pass = 0; pass < 100; ++pass) {
        float out = forward_pass(pass);
        assert(std::isfinite(out));
        sink = sink + out;
        reset();
        assert(used() == 0);
    }
    goose_off;
    cout << "[PASS] Test 4: Neural Network Forward-Pass Simulation\n";

    // 5. Cross-Thread Delete Safety
    goose_on;
    int* shared_arr = new int[256];
    for (int i = 0; i < 256; ++i) {
        shared_arr[i] = i + 100;
    }
    std::thread worker([shared_arr, &sink]() {
        assert(shared_arr[0] == 100);
        sink = sink + shared_arr[0];
        delete[] shared_arr;
    });
    worker.join();
    goose_off;
    assert(used() == 0);
    cout << "[PASS] Test 5: Cross-Thread Delete Safety\n";

    // 6. Throughput Benchmark (10,000 rounds x 5,000 Item structs)
    const int ROUNDS = 10000;
    const int ITEMS_PER_ROUND = 5000;

    goose_off;
    auto std_start = chrono::high_resolution_clock::now();
    for (int r = 0; r < ROUNDS; ++r) {
        Item* batch[ITEMS_PER_ROUND];
        for (int i = 0; i < ITEMS_PER_ROUND; ++i) {
            batch[i] = new Item{i, i * 1.5};
            sink = sink + batch[i]->value;
        }
        for (int i = 0; i < ITEMS_PER_ROUND; ++i) {
            delete batch[i];
        }
    }
    auto std_end = chrono::high_resolution_clock::now();
    double std_ms = chrono::duration<double, milli>(std_end - std_start).count();

    goose_on;
    auto goose_start = chrono::high_resolution_clock::now();
    for (int r = 0; r < ROUNDS; ++r) {
        Item* batch[ITEMS_PER_ROUND];
        for (int i = 0; i < ITEMS_PER_ROUND; ++i) {
            batch[i] = new Item{i, i * 1.5};
            sink = sink + batch[i]->value;
        }
        reset();
    }
    auto goose_end = chrono::high_resolution_clock::now();
    goose_off;

    double goose_ms = chrono::duration<double, milli>(goose_end - goose_start).count();
    double speedup = (goose_ms > 0.0) ? (std_ms / goose_ms) : 0.0;

    cout << "[PASS] Test 6: Throughput Benchmark\n";
    cout << "Standard C++: " << std_ms << " ms\n";
    cout << "Goose Lib:    " << goose_ms << " ms\n";
    cout << "Speedup:      " << speedup << "x\n";
    cout << "ALL TESTS PASSED\n";

    return 0;
}
