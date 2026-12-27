#pragma once

#include <cstdlib>
#include <iostream>

namespace single_window::tests {

// A failed prerequisite must stop the test even inside a callback that catches exceptions.
[[noreturn]] inline void FailRequirement(const char* function, int line, const char* expression) {
    std::cerr << "[FAIL] " << function << " line " << line << ": " << expression << '\n';
    std::exit(EXIT_FAILURE);
}

}  // namespace single_window::tests

#define REQUIRE(condition) \
    do { \
        if (!(condition)) ::single_window::tests::FailRequirement(__func__, __LINE__, #condition); \
    } while (false)
