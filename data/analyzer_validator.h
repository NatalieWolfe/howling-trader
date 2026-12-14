#pragma once

#include "data/analyzer.pb.h"

namespace howling {

inline constexpr int MAX_ANALYZER_DEPTH = 64;
inline constexpr int MAX_ANALYZER_NODES = 256;
inline constexpr int MAX_WINDOW_SIZE = 10'000;

/**
 * @brief Recursively validates an Analyzer configuration proto.
 *
 * Enforces tree depth and node count limits, finite numeric bounds, valid enum
 * values, leaf indicator parameter constraints, and unconditional rejection of
 * lookahead-only analyzers such as ZigZag.
 *
 * @param analyzer_proto Root Analyzer configuration to validate.
 *
 * @throws std::invalid_argument - If any structural or parameter constraint is
 *  violated.
 */
void validate_analyzer(const Analyzer& analyzer_proto);

} // namespace howling
