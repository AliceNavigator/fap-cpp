#pragma once

#include <string>

namespace fap {

enum class Level { Debug = 0, Info = 1, Warning = 2, Error = 3 };

// Emits one log line in this format:
//   2026-11-17 02:25:47.646 | INFO     | module:function:line - message
void log_msg(Level level, const char* module, const char* function, int line,
             const std::string& message);

}  // namespace fap
