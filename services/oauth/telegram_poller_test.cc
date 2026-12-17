#include "services/oauth/telegram_poller.h"

#include <chrono>
#include <future>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include "absl/flags/declare.h"
#include "absl/flags/flag.h"
#include "absl/flags/reflection.h"
#include "api/schwab/configuration.h"
#include "logs/testing/log_capture.h"
#include "services/mock_database.h"
#include "services/oauth/telegram_server_fake.h"
#include "signaling/cancellation.h"
#include "strings/format.h"
#include "strings/json.h"
#include "gmock/gmock.h"
#include "gtest/gtest.h"
#include "json/value.h"

ABSL_DECLARE_FLAG(std::string, telegram_bot_token);
ABSL_DECLARE_FLAG(std::string, telegram_chat_id);

namespace howling::oauth {
namespace {

using ::std::chrono::milliseconds;
using ::std::chrono::seconds;
using ::std::chrono::steady_clock;
using ::testing::_;
using ::testing::HasSubstr;
using ::testing::InSequence;
using ::testing::MatchesRegex;
using ::testing::Not;
using ::testing::StrictMock;

std::future<void> make_void_future() {
  std::promise<void> promise;
  promise.set_value();
  return promise.get_future();
}

class TelegramPollerTest : public ::testing::Test {
protected:
  void SetUp() override {
    absl::SetFlag(&FLAGS_schwab_api_key_id, "test_client_id");
    absl::SetFlag(&FLAGS_schwab_api_key_secret, "test_client_secret");
    absl::SetFlag(
        &FLAGS_schwab_oauth_redirect_url,
        "https://den.lupine.farm/schwab/oauth-callback");
  }

  absl::FlagSaver _flag_saver;
  StrictMock<mock_database> _db;
};

TEST_F(TelegramPollerTest, HandlesValidRefreshAndSavesNoticeTokenBeforeReply) {
  telegram_server_fake server;
  server.enqueue_get_updates_response(R"json({
    "ok": true,
    "result": [
      {
        "update_id": 100,
        "message": {
          "message_id": 1,
          "chat": {"id": "test_chat_id"},
          "text": "  /refresh  "
        }
      }
    ]
  })json");
  server.set_hang_get_updates(true);
  server.start();

  std::string saved_notice_token;
  {
    InSequence seq;
    EXPECT_CALL(
        _db,
        save_notice_token("schwab", MatchesRegex(R"re([a-zA-Z0-9_-]{8})re")))
        .WillOnce([&](std::string_view, std::string_view token) {
          saved_notice_token = std::string{token};
          // Reply must not have been sent before notice_token was saved.
          EXPECT_EQ(server.request_count(), 1u);
          return make_void_future();
        });
  }

  cancellation cancel;
  telegram_poller poller(
      _db, {.poll_timeout = seconds{1}, .ca_cert_pem = server.ca_cert_pem()});
  std::jthread poller_thread([&]() { poller.run(cancel); });

  // Expect: 1st getUpdates -> sendMessage -> 2nd getUpdates (hanging).
  ASSERT_TRUE(server.wait_for_request_count(3, seconds(5)));
  cancel.cancel();
  poller_thread.join();

  const std::vector<telegram_server_fake::recorded_request> reqs =
      server.requests();
  ASSERT_GE(reqs.size(), 3u);

  EXPECT_EQ(
      reqs[0].target,
      "/bot" + std::string{telegram_server_fake::BOT_TOKEN} + "/getUpdates");
  const Json::Value first_poll = to_json(reqs[0].body);
  EXPECT_EQ(first_poll["offset"].asInt64(), 0);
  EXPECT_EQ(first_poll["timeout"].asInt(), 1);

  EXPECT_EQ(
      reqs[1].target,
      "/bot" + std::string{telegram_server_fake::BOT_TOKEN} + "/sendMessage");
  const Json::Value reply = to_json(reqs[1].body);
  EXPECT_EQ(reply["chat_id"].asString(), telegram_server_fake::CHAT_ID);
  EXPECT_THAT(
      reply["text"].asString(),
      HasSubstr(escape_markdown_v2(saved_notice_token)));
  EXPECT_THAT(reply["text"].asString(), HasSubstr("test\\_client\\_id"));

  const Json::Value second_poll = to_json(reqs[2].body);
  EXPECT_EQ(second_poll["offset"].asInt64(), 101);
}

TEST_F(TelegramPollerTest, MatchesBotMentionAndArgsAtTokenBoundary) {
  telegram_server_fake server;
  server.enqueue_get_updates_response(R"json({
    "ok": true,
    "result": [
      {
        "update_id": 200,
        "message": {
          "chat": {"id": 123456789},
          "text": "/refresh@howling_bot now"
        }
      }
    ]
  })json");
  server.set_hang_get_updates(true);
  server.start();
  absl::SetFlag(&FLAGS_telegram_chat_id, "123456789");

  EXPECT_CALL(_db, save_notice_token("schwab", _))
      .WillOnce([](std::string_view, std::string_view) {
        return make_void_future();
      });

  cancellation cancel;
  telegram_poller poller(
      _db, {.poll_timeout = seconds{1}, .ca_cert_pem = server.ca_cert_pem()});
  std::jthread poller_thread([&]() { poller.run(cancel); });

  ASSERT_TRUE(server.wait_for_request_count(3, seconds(5)));
  cancel.cancel();
  poller_thread.join();

  const std::vector<telegram_server_fake::recorded_request> reqs =
      server.requests();
  EXPECT_EQ(
      reqs[1].target,
      "/bot" + std::string{telegram_server_fake::BOT_TOKEN} + "/sendMessage");
  EXPECT_EQ(to_json(reqs[2].body)["offset"].asInt64(), 201);
}

TEST_F(TelegramPollerTest, RejectsWrongChatIdAndNonRefreshAndAdvancesOffset) {
  telegram_server_fake server;
  server.enqueue_get_updates_response(R"json({
    "ok": true,
    "result": [
      {
        "update_id": 50,
        "message": {
          "chat": {"id": 999999},
          "text": "/refresh"
        }
      },
      {
        "update_id": 51,
        "message": {
          "chat": {"id": "test_chat_id"},
          "text": "/refreshing"
        }
      },
      {
        "update_id": 52,
        "message": {
          "chat": {"id": "test_chat_id"},
          "text": "/refresh@"
        }
      },
      {
        "update_id": 53,
        "message": {
          "chat": {"id": "test_chat_id"},
          "text": "hello world"
        }
      },
      {
        "update_id": 54,
        "edited_message": {
          "chat": {"id": "test_chat_id"},
          "text": "/refresh"
        }
      }
    ]
  })json");
  server.set_hang_get_updates(true);
  server.start();

  // StrictMock<_db> ensures save_notice_token is never called.
  cancellation cancel;
  telegram_poller poller(
      _db, {.poll_timeout = seconds{1}, .ca_cert_pem = server.ca_cert_pem()});
  std::jthread poller_thread([&]() { poller.run(cancel); });

  ASSERT_TRUE(server.wait_for_request_count(2, seconds(5)));
  cancel.cancel();
  poller_thread.join();

  const std::vector<telegram_server_fake::recorded_request> reqs =
      server.requests();
  ASSERT_EQ(reqs.size(), 2u);
  EXPECT_EQ(
      reqs[0].target,
      "/bot" + std::string{telegram_server_fake::BOT_TOKEN} + "/getUpdates");
  EXPECT_EQ(
      reqs[1].target,
      "/bot" + std::string{telegram_server_fake::BOT_TOKEN} + "/getUpdates");
  EXPECT_EQ(to_json(reqs[1].body)["offset"].asInt64(), 55);
}

TEST_F(TelegramPollerTest, CancellationAbortsActiveLongPollPromptly) {
  telegram_server_fake server;
  server.set_hang_get_updates(true);
  server.start();

  cancellation cancel;
  telegram_poller poller(
      _db, {.poll_timeout = seconds{30}, .ca_cert_pem = server.ca_cert_pem()});
  std::jthread poller_thread([&]() { poller.run(cancel); });

  ASSERT_TRUE(server.wait_for_request_count(1, seconds(5)));

  const steady_clock::time_point before_cancel = steady_clock::now();
  cancel.cancel();
  poller_thread.join();
  const milliseconds elapsed = std::chrono::duration_cast<milliseconds>(
      steady_clock::now() - before_cancel);

  EXPECT_LT(elapsed, seconds(1));
}

TEST_F(TelegramPollerTest, NeverLogsBotTokenOnError) {
  telegram_server_fake server;
  server.enqueue_get_updates_response("internal error", 500);
  server.set_hang_get_updates(true);
  server.start();

  testing::log_capture log_capture;
  cancellation cancel;
  telegram_poller poller(
      _db, {.poll_timeout = seconds{1}, .ca_cert_pem = server.ca_cert_pem()});
  std::jthread poller_thread([&]() { poller.run(cancel); });

  ASSERT_TRUE(server.wait_for_request_count(2, seconds(5)));
  cancel.cancel();
  poller_thread.join();

  const std::vector<std::string> warnings = log_capture.warnings();
  EXPECT_FALSE(warnings.empty());
  for (const std::string& msg : log_capture.all_messages()) {
    EXPECT_THAT(msg, Not(HasSubstr(telegram_server_fake::BOT_TOKEN)));
    EXPECT_THAT(msg, Not(HasSubstr("/bot")));
  }
}

TEST_F(TelegramPollerTest, MatchesExactBotMentionAndRefreshWithArgs) {
  telegram_server_fake server;
  server.enqueue_get_updates_response(R"json({
    "ok": true,
    "result": [
      {
        "update_id": 300,
        "message": {
          "chat": {"id": -1001234567890},
          "text": "/refresh@MyBotName"
        }
      },
      {
        "update_id": 301,
        "message": {
          "chat": {"id": "-1001234567890"},
          "text": "/refresh extra"
        }
      },
      {
        "update_id": 302,
        "message": {
          "chat": {"id": -1001234567890},
          "text": "/refresh@MyBotName extra"
        }
      },
      {
        "update_id": 303,
        "message": {
          "chat": {"id": -1001234567890},
          "text": "/refresh@MyBotName!bad"
        }
      }
    ]
  })json");
  server.set_hang_get_updates(true);
  server.start();
  absl::SetFlag(&FLAGS_telegram_chat_id, "-1001234567890");

  EXPECT_CALL(_db, save_notice_token("schwab", _))
      .Times(3)
      .WillRepeatedly([](std::string_view, std::string_view) {
        return make_void_future();
      });

  cancellation cancel;
  telegram_poller poller(
      _db, {.poll_timeout = seconds{1}, .ca_cert_pem = server.ca_cert_pem()});
  std::jthread poller_thread([&]() { poller.run(cancel); });

  // 1st getUpdates + 3 sendMessage replies + 2nd getUpdates.
  ASSERT_TRUE(server.wait_for_request_count(5, seconds(5)));
  cancel.cancel();
  poller_thread.join();

  const std::vector<telegram_server_fake::recorded_request> reqs =
      server.requests();
  ASSERT_GE(reqs.size(), 5u);
  EXPECT_EQ(to_json(reqs[4].body)["offset"].asInt64(), 304);
}

TEST_F(TelegramPollerTest, MalformedUpdatesAndSendOutageDoNotSpinLoop) {
  telegram_server_fake server;
  server.enqueue_get_updates_response(R"json({
    "ok": true,
    "result": [
      "not_an_object",
      {
        "message": {
          "chat": {"id": "test_chat_id"},
          "text": "/refresh"
        }
      },
      {
        "update_id": true,
        "message": {
          "chat": {"id": "test_chat_id"},
          "text": "/refresh"
        }
      },
      {
        "update_id": 59,
        "message": null
      },
      {
        "update_id": 60,
        "message": {
          "chat": null,
          "text": "/refresh"
        }
      },
      {
        "update_id": 61,
        "message": {
          "chat": {"id": true},
          "text": "/refresh"
        }
      },
      {
        "update_id": 62,
        "message": {
          "chat": {"id": 12.5},
          "text": "/refresh"
        }
      },
      {
        "update_id": 63,
        "message": {
          "chat": {"id": "test_chat_id"},
          "text": "/refresh"
        }
      }
    ]
  })json");
  server.set_send_message_error_count(1, 500, "telegram send outage");
  server.enqueue_get_updates_response(R"json({
    "ok": true,
    "result": [
      {
        "update_id": 64,
        "message": {
          "chat": {"id": "test_chat_id"},
          "text": "/refresh"
        }
      }
    ]
  })json");
  server.set_hang_get_updates(true);
  server.start();

  EXPECT_CALL(_db, save_notice_token("schwab", _))
      .Times(2)
      .WillRepeatedly([](std::string_view, std::string_view) {
        return make_void_future();
      });

  cancellation cancel;
  telegram_poller poller(
      _db, {.poll_timeout = seconds{1}, .ca_cert_pem = server.ca_cert_pem()});
  std::jthread poller_thread([&]() { poller.run(cancel); });

  // 1st getUpdates -> failed sendMessage -> 2nd getUpdates -> ok sendMessage ->
  // 3rd getUpdates.
  ASSERT_TRUE(server.wait_for_request_count(5, seconds(5)));
  cancel.cancel();
  poller_thread.join();

  const std::vector<telegram_server_fake::recorded_request> reqs =
      server.requests();
  ASSERT_GE(reqs.size(), 5u);
  EXPECT_EQ(to_json(reqs[2].body)["offset"].asInt64(), 64);
  EXPECT_EQ(to_json(reqs[4].body)["offset"].asInt64(), 65);
}

TEST_F(
    TelegramPollerTest,
    IgnoresOutOfRangeUpdateIdsAndProcessesSubsequentValidUpdates) {
  telegram_server_fake server;
  server.enqueue_get_updates_response(R"json({
    "ok": true,
    "result": [
      {
        "update_id": 18446744073709551615,
        "message": {
          "chat": {"id": "test_chat_id"},
          "text": "/refresh"
        }
      },
      {
        "update_id": -1,
        "message": {
          "chat": {"id": "test_chat_id"},
          "text": "/refresh"
        }
      },
      {
        "update_id": 9223372036854775807,
        "message": {
          "chat": {"id": "test_chat_id"},
          "text": "/refresh"
        }
      },
      {
        "update_id": 300,
        "message": {
          "chat": {"id": "test_chat_id"},
          "text": "/refresh"
        }
      }
    ]
  })json");
  server.set_hang_get_updates(true);
  server.start();

  EXPECT_CALL(_db, save_notice_token("schwab", _))
      .WillOnce([](std::string_view, std::string_view) {
        return make_void_future();
      });

  cancellation cancel;
  telegram_poller poller(
      _db, {.poll_timeout = seconds{1}, .ca_cert_pem = server.ca_cert_pem()});
  std::jthread poller_thread([&]() { poller.run(cancel); });

  // 1st getUpdates -> 1 sendMessage (for update_id 300) -> 2nd getUpdates.
  ASSERT_TRUE(server.wait_for_request_count(3, seconds(5)));
  cancel.cancel();
  poller_thread.join();

  const std::vector<telegram_server_fake::recorded_request> reqs =
      server.requests();
  ASSERT_GE(reqs.size(), 3u);
  EXPECT_EQ(
      reqs[1].target,
      "/bot" + std::string{telegram_server_fake::BOT_TOKEN} + "/sendMessage");
  EXPECT_EQ(to_json(reqs[2].body)["offset"].asInt64(), 301);
}

TEST_F(TelegramPollerTest, HandlesHelpCommandAndListsAvailableCommands) {
  telegram_server_fake server;
  server.enqueue_get_updates_response(R"json({
    "ok": true,
    "result": [
      {
        "update_id": 400,
        "message": {
          "message_id": 1,
          "chat": {"id": "test_chat_id"},
          "text": "  /help  "
        }
      }
    ]
  })json");
  server.set_hang_get_updates(true);
  server.start();

  // StrictMock<_db> ensures /help does not touch the database.
  cancellation cancel;
  telegram_poller poller(
      _db, {.poll_timeout = seconds{1}, .ca_cert_pem = server.ca_cert_pem()});
  std::jthread poller_thread([&]() { poller.run(cancel); });

  // Expect: 1st getUpdates -> sendMessage -> 2nd getUpdates (hanging).
  ASSERT_TRUE(server.wait_for_request_count(3, seconds(5)));
  cancel.cancel();
  poller_thread.join();

  const std::vector<telegram_server_fake::recorded_request> reqs =
      server.requests();
  ASSERT_GE(reqs.size(), 3u);

  EXPECT_EQ(
      reqs[1].target,
      "/bot" + std::string{telegram_server_fake::BOT_TOKEN} + "/sendMessage");
  const Json::Value reply = to_json(reqs[1].body);
  EXPECT_EQ(reply["chat_id"].asString(), telegram_server_fake::CHAT_ID);
  EXPECT_THAT(reply["text"].asString(), HasSubstr("/help"));
  EXPECT_THAT(reply["text"].asString(), HasSubstr("/refresh"));
  EXPECT_EQ(to_json(reqs[2].body)["offset"].asInt64(), 401);
}

TEST_F(
    TelegramPollerTest,
    HandlesHelpWithBotMentionAndArgsAndIgnoresMalformedOrUnauthorized) {
  telegram_server_fake server;
  server.enqueue_get_updates_response(R"json({
    "ok": true,
    "result": [
      {
        "update_id": 500,
        "message": {
          "chat": {"id": 999999},
          "text": "/help"
        }
      },
      {
        "update_id": 501,
        "message": {
          "chat": {"id": "test_chat_id"},
          "text": "/helping"
        }
      },
      {
        "update_id": 502,
        "message": {
          "chat": {"id": "test_chat_id"},
          "text": "/help@"
        }
      },
      {
        "update_id": 503,
        "message": {
          "chat": {"id": "test_chat_id"},
          "text": "/help@MyBot!bad"
        }
      },
      {
        "update_id": 504,
        "message": {
          "chat": {"id": "test_chat_id"},
          "text": "/help@howling_bot"
        }
      },
      {
        "update_id": 505,
        "message": {
          "chat": {"id": "test_chat_id"},
          "text": "/help extra"
        }
      },
      {
        "update_id": 506,
        "message": {
          "chat": {"id": "test_chat_id"},
          "text": "/help@howling_bot extra"
        }
      }
    ]
  })json");
  server.set_hang_get_updates(true);
  server.start();

  cancellation cancel;
  telegram_poller poller(
      _db, {.poll_timeout = seconds{1}, .ca_cert_pem = server.ca_cert_pem()});
  std::jthread poller_thread([&]() { poller.run(cancel); });

  // 1st getUpdates + 3 sendMessage replies (504, 505, 506) + 2nd getUpdates.
  ASSERT_TRUE(server.wait_for_request_count(5, seconds(5)));
  cancel.cancel();
  poller_thread.join();

  const std::vector<telegram_server_fake::recorded_request> reqs =
      server.requests();
  ASSERT_GE(reqs.size(), 5u);
  const std::string send_target =
      "/bot" + std::string{telegram_server_fake::BOT_TOKEN} + "/sendMessage";
  EXPECT_EQ(reqs[1].target, send_target);
  EXPECT_EQ(reqs[2].target, send_target);
  EXPECT_EQ(reqs[3].target, send_target);
  EXPECT_EQ(to_json(reqs[4].body)["offset"].asInt64(), 507);
}

TEST_F(TelegramPollerTest, HelpSendOutageLogsErrorAndContinuesPolling) {
  telegram_server_fake server;
  server.enqueue_get_updates_response(R"json({
    "ok": true,
    "result": [
      {
        "update_id": 600,
        "message": {
          "chat": {"id": "test_chat_id"},
          "text": "/help"
        }
      }
    ]
  })json");
  server.set_send_message_error_count(1, 500, "telegram send outage");
  server.enqueue_get_updates_response(R"json({
    "ok": true,
    "result": [
      {
        "update_id": 601,
        "message": {
          "chat": {"id": "test_chat_id"},
          "text": "/help"
        }
      }
    ]
  })json");
  server.set_hang_get_updates(true);
  server.start();

  cancellation cancel;
  telegram_poller poller(
      _db, {.poll_timeout = seconds{1}, .ca_cert_pem = server.ca_cert_pem()});
  std::jthread poller_thread([&]() { poller.run(cancel); });

  // 1st getUpdates -> failed sendMessage -> 2nd getUpdates -> ok sendMessage ->
  // 3rd getUpdates.
  ASSERT_TRUE(server.wait_for_request_count(5, seconds(5)));
  cancel.cancel();
  poller_thread.join();

  const std::vector<telegram_server_fake::recorded_request> reqs =
      server.requests();
  ASSERT_GE(reqs.size(), 5u);
  EXPECT_EQ(to_json(reqs[2].body)["offset"].asInt64(), 601);
  EXPECT_EQ(to_json(reqs[4].body)["offset"].asInt64(), 602);
}

} // namespace
} // namespace howling::oauth
