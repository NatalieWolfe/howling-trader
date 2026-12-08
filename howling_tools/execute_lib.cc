#include "howling_tools/execute_lib.h"

namespace howling {

void finalize_summary_metrics(metrics& m, const trading_state& state) {
  m.available_funds = state.available_funds;
  m.assets_value = state.total_positions_value();
}

} // namespace howling
