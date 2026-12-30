#pragma once
#include <iostream>
#include <source_location>
#include <string>

void inline logError(const std::string& msg) {
  std::cerr << "[ERROR] Assertion failed at " << msg << std::endl;
}

#define U_ASSERT(condition)                                \
  if (!(condition)) {                                      \
    const auto location = std::source_location::current(); \
    logError(std::string(location.file_name()) + ":" +     \
             std::to_string(location.line()));             \
    std::exit(1);                                          \
  }
