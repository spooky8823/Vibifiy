#ifndef VIBRIUM_DIAGNOSTICS_H_
#define VIBRIUM_DIAGNOSTICS_H_
#include <chrono>
#include <iostream>
#include <mutex>
#include <string>
namespace vibrium {
inline void LogDiagnostic(const std::string& category, const std::string& message) {
  static std::mutex mutex;
  const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
      std::chrono::steady_clock::now().time_since_epoch()).count();
  std::lock_guard<std::mutex> lock(mutex);
  std::clog << "[VIBRIUM +" << ms << "ms][" << category << "] " << message << std::endl;
}
}
#endif
