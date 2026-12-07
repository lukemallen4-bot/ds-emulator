// Tiny test helper: CHECK(expr) counts the check and prints the line if it fails.
#pragma once
#include <cstdio>

inline int checks = 0, failures = 0;
#define CHECK(expr) do { checks++; if (!(expr)) { failures++; \
    std::printf("  FAIL %s:%d: %s\n", __FILE__, __LINE__, #expr); } } while (0)
