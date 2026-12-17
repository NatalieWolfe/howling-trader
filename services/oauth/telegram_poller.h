#pragma once

#include <chrono>
#include <cstdint>
#include <string>

#include "services/database.h"
#include "signaling/cancellation.h"
#include "json/value.h"

namespace howling::oauth {

/**
 * @brief Configuration for the Telegram `getUpdates` long-polling loop.
 */
struct telegram_poller_options {
  std::chrono::seconds poll_timeout{30};
  // Optional PEM-encoded CA certificate for TLS verification. Uses system
  // default verification paths when empty.
  std::string ca_cert_pem = "";
};

/**
 * @brief Outbound Telegram Bot API long poller that handles `/help` and
 * `/refresh` commands.
 */
class telegram_poller {
public:
  explicit telegram_poller(database& db, telegram_poller_options options = {});
  telegram_poller(const telegram_poller&) = delete;
  telegram_poller& operator=(const telegram_poller&) = delete;

  /**
   * @brief Polls Telegram `getUpdates` until `cancel` is triggered.
   */
  void run(const cancellation& cancel);

private:
  // Executes a single long-poll `getUpdates` request and dispatches results.
  void _poll_once(const cancellation& cancel);

  // Advances `_next_offset` and dispatches authorized bot commands.
  void _process_updates(const Json::Value& updates);

  // Sends the list of supported Telegram bot commands.
  void _handle_help_command();

  // Generates a fresh notice token, persists it, and sends the Schwab OAuth URL
  // to Telegram.
  void _handle_refresh_command();

  database& _db;
  telegram_poller_options _options;
  std::int64_t _next_offset = 0;
};

} // namespace howling::oauth
