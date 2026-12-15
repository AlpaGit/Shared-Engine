#pragma once

#include <cstdlib>
#include <iostream>

inline void Check(bool success, const char* expression, const char* file, int line) {
    if (success) return;
    std::cerr << file << ':' << line << ": " << expression << '\n';
    std::exit(EXIT_FAILURE);
}

#define CHECK(expression) Check(static_cast<bool>(expression), #expression, __FILE__, __LINE__)
