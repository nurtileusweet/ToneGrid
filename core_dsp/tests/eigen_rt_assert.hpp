#pragma once

#ifndef EIGEN_RUNTIME_NO_MALLOC
#define EIGEN_RUNTIME_NO_MALLOC
#endif

#include <cstdlib>
#include <iostream>

#undef eigen_assert
#define eigen_assert(x)                                                                         \
    do {                                                                                        \
        if (!(x)) {                                                                             \
            std::cerr << "FATAL EIGEN ASSERTION FAILED (heap malloc in RT path!): " #x << "\n"; \
            std::abort();                                                                       \
        }                                                                                       \
    } while (false)
