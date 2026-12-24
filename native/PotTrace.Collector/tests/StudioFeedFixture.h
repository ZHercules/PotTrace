#pragma once
#include <cstdint>

struct Fixture {
    int depth{}, queries{}, frames{}, closes{}, starts{}, flushes{};
    void* owner{};
    unsigned width{}, height{}, stride{};
    int matrix{};
    int64_t pts{}, duration{}, stream{};
    unsigned char marker{};
};
