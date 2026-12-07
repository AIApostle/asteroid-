#include <iostream>
#include <cstdlib>
#include <unistd.h>

#include "asteroid/log.hpp"

int main() {
    std::cout << "==================================" << std::endl;
    std::cout << "       ASTEROID ROBOTICS OS       " << std::endl;
    std::cout << "==================================" << std::endl;

    asteroid::log(asteroid::LogLevel::info, "hello", "Asteroid runtime: ONLINE");
#if defined(__QNXNTO__)
    asteroid::log(asteroid::LogLevel::info, "hello", "Operating environment: QNX");
#else
    asteroid::log(asteroid::LogLevel::info, "hello", "Operating environment: host");
#endif
    std::cout << "Process ID: " << getpid() << std::endl;

    return EXIT_SUCCESS;
}
