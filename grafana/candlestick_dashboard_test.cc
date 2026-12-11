#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

#include "environment/runfiles.h"
#include "files/files.h"
#include "strings/json.h"
#include "gmock/gmock.h"
#include "gtest/gtest.h"
#include "json/value.h"

namespace howling {
namespace {

namespace fs = ::std::filesystem;

using ::testing::Contains;
using ::testing::ElementsAre;
using ::testing::HasSubstr;

constexpr std::string_view DASHBOARD_RUNFILE =
    "howling-trader/grafana/dashboards/candlestick.json";
constexpr std::string_view PROVISIONING_RUNFILE =
    "howling-trader/grafana/provisioning/dashboards/dashboards.yaml";

/**
 * @brief Loads and parses the provisioned candlestick dashboard JSON.
 */
Json::Value load_dashboard_json() {
  std::string path = runfile(DASHBOARD_RUNFILE);
  return to_json(files::read_file(path));
}

/**
 * @brief Finds a template variable object by name in `templating.list`.
 */
const Json::Value*
find_template_variable(const Json::Value& dashboard, std::string_view name) {
  const Json::Value& list = dashboard["templating"]["list"];
  for (const Json::Value& item : list) {
    if (item["name"].asString() == name) return &item;
  }
  return nullptr;
}

TEST(CandlestickDashboardTest, DashboardsDirectoryContainsOnlyCandlestick) {
  fs::path dashboard_path = runfile(DASHBOARD_RUNFILE);
  ASSERT_TRUE(fs::exists(dashboard_path));

  std::vector<std::string> entries;
  for (const fs::directory_entry& entry :
       fs::directory_iterator(dashboard_path.parent_path())) {
    entries.push_back(entry.path().filename().string());
  }
  EXPECT_THAT(entries, ElementsAre("candlestick.json"));
}

TEST(CandlestickDashboardTest, MetadataAndAutoRefreshAreConfigured) {
  Json::Value dashboard = load_dashboard_json();
  EXPECT_EQ(dashboard["uid"].asString(), "howling-candlestick");
  EXPECT_EQ(dashboard["refresh"].asString(), "5s");
  EXPECT_FALSE(dashboard["editable"].asBool());
  EXPECT_EQ(dashboard["time"]["to"].asString(), "now");

  std::vector<std::string> intervals;
  for (const Json::Value& interval :
       dashboard["timepicker"]["refresh_intervals"]) {
    intervals.push_back(interval.asString());
  }
  EXPECT_THAT(intervals, Contains("5s"));
}

TEST(CandlestickDashboardTest, TemplateVariablesIncludeSymbolAndBucket) {
  Json::Value dashboard = load_dashboard_json();
  ASSERT_TRUE(dashboard["templating"]["list"].isArray());

  const Json::Value* symbol = find_template_variable(dashboard, "symbol");
  ASSERT_NE(symbol, nullptr);
  EXPECT_EQ((*symbol)["type"].asString(), "query");
  EXPECT_EQ((*symbol)["datasource"]["uid"].asString(), "howling-postgres");
  EXPECT_FALSE((*symbol)["multi"].asBool());
  EXPECT_FALSE((*symbol)["includeAll"].asBool());
  EXPECT_THAT((*symbol)["query"].asString(), HasSubstr("enum_symbols"));
  EXPECT_THAT((*symbol)["query"].asString(), HasSubstr("id > 0"));

  const Json::Value* bucket = find_template_variable(dashboard, "bucket");
  ASSERT_NE(bucket, nullptr);
  EXPECT_EQ((*bucket)["type"].asString(), "custom");
  EXPECT_FALSE((*bucket)["multi"].asBool());
  EXPECT_FALSE((*bucket)["includeAll"].asBool());

  std::vector<std::string> bucket_values;
  for (const Json::Value& option : (*bucket)["options"]) {
    bucket_values.push_back(option["value"].asString());
  }
  EXPECT_THAT(
      bucket_values, ElementsAre("auto", "1m", "5m", "15m", "20m", "1h", "1d"));

  const Json::Value* trade_mode =
      find_template_variable(dashboard, "trade_mode");
  ASSERT_NE(trade_mode, nullptr);
  EXPECT_EQ((*trade_mode)["type"].asString(), "custom");
  EXPECT_EQ((*trade_mode)["current"]["value"].asString(), "live");
  std::vector<std::string> mode_values;
  for (const Json::Value& option : (*trade_mode)["options"]) {
    mode_values.push_back(option["value"].asString());
  }
  EXPECT_THAT(mode_values, ElementsAre("live", "dry_run", "all"));
}

TEST(CandlestickDashboardTest, SingleCandlestickPanelAndSqlAreConfigured) {
  Json::Value dashboard = load_dashboard_json();
  const Json::Value& panels = dashboard["panels"];
  ASSERT_TRUE(panels.isArray());
  ASSERT_EQ(panels.size(), 1u);

  const Json::Value& panel = panels[0];
  EXPECT_EQ(panel["type"].asString(), "candlestick");
  EXPECT_TRUE(panel["options"]["includeAllFields"].asBool());

  const Json::Value& fields = panel["options"]["fields"];
  EXPECT_EQ(fields["open"].asString(), "open");
  EXPECT_EQ(fields["high"].asString(), "high");
  EXPECT_EQ(fields["low"].asString(), "low");
  EXPECT_EQ(fields["close"].asString(), "close");
  EXPECT_EQ(fields["volume"].asString(), "volume");

  ASSERT_TRUE(panel["targets"].isArray());
  ASSERT_EQ(panel["targets"].size(), 3u);
  for (const Json::Value& target : panel["targets"]) {
    EXPECT_EQ(target["datasource"]["uid"].asString(), "howling-postgres");
    EXPECT_EQ(target["format"].asString(), "table");
    EXPECT_TRUE(target["rawQuery"].asBool());
    EXPECT_FALSE(target["rawSql"].asString().empty());
  }

  std::vector<std::string> override_fields;
  for (const Json::Value& ov : panel["fieldConfig"]["overrides"]) {
    override_fields.push_back(ov["matcher"]["options"].asString());
  }
  EXPECT_THAT(override_fields, ElementsAre("volume", "buy", "sell"));

  const Json::Value& annotations = dashboard["annotations"]["list"];
  ASSERT_TRUE(annotations.isArray());
  ASSERT_EQ(annotations.size(), 2u);
  EXPECT_EQ(annotations[0]["name"].asString(), "Buys");
  EXPECT_EQ(annotations[1]["name"].asString(), "Sells");
  for (const Json::Value& anno : annotations) {
    EXPECT_TRUE(anno["enable"].asBool());
    EXPECT_FALSE(anno["hide"].asBool());
    EXPECT_EQ(anno["datasource"]["uid"].asString(), "howling-postgres");
    EXPECT_FALSE(anno["target"]["rawSql"].asString().empty());
  }
}

TEST(CandlestickDashboardTest, ProvisioningConfigEnforcesDeclarativeSync) {
  std::string yaml = files::read_file(runfile(PROVISIONING_RUNFILE));
  EXPECT_THAT(yaml, HasSubstr("disableDeletion: false"));
  EXPECT_THAT(yaml, HasSubstr("allowUiUpdates: false"));
  EXPECT_THAT(yaml, HasSubstr("path: /var/lib/grafana/dashboards"));
}

} // namespace
} // namespace howling
