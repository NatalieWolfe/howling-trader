#include "services/oauth/notification.h"

#include <chrono>
#include <memory>
#include <string>
#include <thread>

#include "absl/flags/declare.h"
#include "absl/flags/flag.h"
#include "services/oauth/telegram_server_fake.h"
#include "strings/json.h"
#include "gtest/gtest.h"

// We need these for the manual override test
ABSL_DECLARE_FLAG(std::string, telegram_bot_token);
ABSL_DECLARE_FLAG(std::string, telegram_chat_id);

namespace howling::oauth {
namespace {

TEST(NotificationTest, SendNotificationSendsCorrectSSLRequest) {
  telegram_server_fake server;
  server.start();

  EXPECT_NO_THROW(send_notification("Hello Telegram SSL!"));

  EXPECT_EQ(
      server.last_request_target(),
      std::format("/bot{}/sendMessage", telegram_server_fake::BOT_TOKEN));

  Json::Value body = to_json(server.last_request_body());
  EXPECT_EQ(body["chat_id"].asString(), telegram_server_fake::CHAT_ID);
  EXPECT_EQ(body["text"].asString(), "Hello Telegram SSL\\!");
}

TEST(NotificationTest, ThrowsOnMissingConfig) {
  // Use fake server without auto-configuration to test missing flags.
  telegram_server_fake server(/*configure_flags=*/false);

  absl::SetFlag(&FLAGS_telegram_bot_token, "");
  absl::SetFlag(&FLAGS_telegram_chat_id, "");

  EXPECT_THROW(send_notification("test"), std::runtime_error);
}

TEST(NotificationTest, CheckTelegramFlagsSucceedsWhenSet) {
  absl::SetFlag(&FLAGS_telegram_bot_token, "bot_token");
  absl::SetFlag(&FLAGS_telegram_chat_id, "chat_id");

  EXPECT_NO_THROW(check_telegram_flags());
}

TEST(NotificationTest, CheckTelegramFlagsThrowsOnMissingBotToken) {
  absl::SetFlag(&FLAGS_telegram_bot_token, "");
  absl::SetFlag(&FLAGS_telegram_chat_id, "chat_id");

  EXPECT_THROW(check_telegram_flags(), std::runtime_error);
}

TEST(NotificationTest, CheckTelegramFlagsThrowsOnMissingChatId) {
  absl::SetFlag(&FLAGS_telegram_bot_token, "bot_token");
  absl::SetFlag(&FLAGS_telegram_chat_id, "");

  EXPECT_THROW(check_telegram_flags(), std::runtime_error);
}

} // namespace
} // namespace howling::oauth
