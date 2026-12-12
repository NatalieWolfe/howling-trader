#pragma once

#include "data/analyzer.h"
#include "data/stock.pb.h"
#include "trading/trading_state.h"

namespace howling {

/**
 * @brief Analyzer looking at the operating time of the market.
 *
 * Emits HOLD (1.0) outside regular market hours and during the opening buffer
 * before 10:00 AM ET, NO_ACTION during mid-day operating hours (10:00 AM to
 * 2:00 PM ET), HOLD ramping linearly from 0.0 to 1.0 during the late-day buy
 * taper window (2:00 PM to 3:00 PM ET), HOLD (1.0) during the buy-cutoff
 * wind-down window (3:00 PM to 3:30 PM ET), and SELL (1.0) when holding shares
 * (or HOLD otherwise) starting at 3:30 PM ET.
 */
class market_hours_analyzer : public analyzer {
public:
  decision analyze(stock::Symbol symbol, const trading_state& data) override;

  /**
   * @brief Returns true when regular market trading is active and past the
   * opening buffer (10:00 AM ET).
   */
  [[nodiscard]] bool is_trading_allowed(const trading_state& data) const;
};

} // namespace howling
