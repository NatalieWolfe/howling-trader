#pragma once

#include "data/analyzer.pb.h"

namespace howling {

inline constexpr int MAX_ANALYZER_DEPTH = 64;
inline constexpr int MAX_ANALYZER_NODES = 256;
inline constexpr int MAX_WINDOW_SIZE = 10'000;

/**
 * @brief Performs server-level structural validation on an Analyzer proto.
 *
 * Enforces tree depth and node count limits, verifies that the analyzer type is
 * set and recognized, and unconditionally rejects lookahead-only analyzers such
 * as ZigZag. Analyzer-specific option validation is delegated to each analyzer
 * constructor during `load_analyzer()`.
 *
 * @param analyzer_proto Root Analyzer configuration to validate.
 *
 * @throws std::invalid_argument - If any structural or server-level constraint
 *  is violated.
 */
void validate_analyzer(const Analyzer& analyzer_proto);

} // namespace howling
