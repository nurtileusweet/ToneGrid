#pragma once

#ifndef EIGEN_RUNTIME_NO_MALLOC
#define EIGEN_RUNTIME_NO_MALLOC
#endif

#include <cstdlib>
#include <iostream>

#undef eigen_assert
#define eigen_assert(...)                                                                              \
    do {                                                                                               \
        if (!(__VA_ARGS__)) {                                                                          \
            std::cerr << "FATAL EIGEN ASSERTION FAILED (heap malloc in RT path!): " #__VA_ARGS__ "\n"; \
            std::abort();                                                                              \
        }                                                                                              \
    } while (false)
