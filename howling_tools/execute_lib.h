#pragma once

#include "trading/metrics.h"
#include "trading/trading_state.h"

namespace howling {

/**
 * @brief Populates end-of-session balance and asset valuation fields on `m`.
 *
 * Updates `m.available_funds` and `m.assets_value` from `state` while
 * preserving all other fields (`name`, `initial_funds`, `sales`,
 * `profitable_sales`, and `deltas`).
 *
 * @param m     Summary metrics struct to finalize in place.
 * @param state Final trading session state used to read funds and positions.
 */
void finalize_summary_metrics(metrics& m, const trading_state& state);

} // namespace howling
