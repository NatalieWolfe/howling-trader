#pragma once

#include <functional>
#include <memory>

#include "data/analyzer.h"
#include "data/analyzer.pb.h"

namespace howling::logical {

/**
 * @brief Callback invoked to construct child Analyzer nodes recursively.
 */
using analyzer_loader =
    std::function<std::unique_ptr<analyzer>(const Analyzer&)>;

/**
 * @brief Instantiates a logical or combinator analyzer from @p config.
 *
 * @param config     Proto configuration describing the logical analyzer node.
 * @param load_child Callback used to construct nested child analyzers.
 *
 * @throws std::invalid_argument - When @p load_child is empty or @p config
 *  has an unset or invalid kind.
 * @throws std::logic_error - When a logical analyzer kind is not yet
 *  implemented.
 *
 * @return Constructed analyzer instance.
 */
[[nodiscard]] std::unique_ptr<analyzer> load_logical_analyzer(
    const Analyzer::Logical& config, const analyzer_loader& load_child);

} // namespace howling::logical
