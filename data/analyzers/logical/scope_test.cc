#include "data/analyzers/logical/scope.h"

#include <memory>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "data/analyzer.h"
#include "data/analyzer.pb.h"
#include "data/analyzers/logical/fake_analyzer.h"
#include "data/analyzers/logical/load_logical_analyzer.h"
#include "data/analyzers/logical/signal_cache.h"
#include "data/analyzers/logical/signal_reference.h"
#include "data/load_analyzer.h"
#include "data/stock.pb.h"
#include "data/trade.pb.h"
#include "trading/trading_state.h"
#include "gtest/gtest.h"

namespace howling::logical {
namespace {

class multi_child_analyzer : public analyzer {
public:
  explicit multi_child_analyzer(std::vector<std::unique_ptr<analyzer>> children)
      : _children(std::move(children)) {}

  decision analyze(stock::Symbol symbol, const trading_state& data) override {
    decision last = NO_ACTION;
    for (std::unique_ptr<analyzer>& child : _children) {
      last = child->analyze(symbol, data);
    }
    return last;
  }

private:
  std::vector<std::unique_ptr<analyzer>> _children;
};

class callback_analyzer : public analyzer {
public:
  explicit callback_analyzer(fake_analyzer::decision_callback callback)
      : _callback(std::move(callback)) {}

  decision analyze(stock::Symbol symbol, const trading_state& data) override {
    return _callback(symbol, data);
  }

private:
  fake_analyzer::decision_callback _callback;
};

Analyzer make_signal_reference_proto(const std::string& name) {
  Analyzer proto;
  proto.mutable_logical()->mutable_signal_reference()->set_name(name);
  return proto;
}

TEST(ScopeTest, RejectsInvalidConstructorArguments) {
  EXPECT_THROW(signal_reference_analyzer(""), std::invalid_argument);

  std::unordered_map<std::string, std::unique_ptr<analyzer>> empty_signals;
  EXPECT_THROW(
      scope_analyzer(
          std::move(empty_signals), std::make_unique<fake_analyzer>()),
      std::invalid_argument);

  std::unordered_map<std::string, std::unique_ptr<analyzer>> empty_name;
  empty_name.emplace("", std::make_unique<fake_analyzer>());
  EXPECT_THROW(
      scope_analyzer(std::move(empty_name), std::make_unique<fake_analyzer>()),
      std::invalid_argument);

  std::unordered_map<std::string, std::unique_ptr<analyzer>> null_signal;
  null_signal.emplace("sig", nullptr);
  EXPECT_THROW(
      scope_analyzer(std::move(null_signal), std::make_unique<fake_analyzer>()),
      std::invalid_argument);

  std::unordered_map<std::string, std::unique_ptr<analyzer>> valid_signals;
  valid_signals.emplace("sig", std::make_unique<fake_analyzer>());
  EXPECT_THROW(
      scope_analyzer(std::move(valid_signals), nullptr), std::invalid_argument);

  Analyzer::Logical::Scope proto_scope;
  (*proto_scope.mutable_signals())["sig"].mutable_noop();
  proto_scope.mutable_body()->mutable_noop();
  EXPECT_THROW(
      scope_analyzer(proto_scope, analyzer_loader{}), std::invalid_argument);

  Analyzer::Logical::Scope empty_proto_scope;
  empty_proto_scope.mutable_body()->mutable_noop();
  auto noop_loader = [](const Analyzer&) {
    return std::make_unique<fake_analyzer>();
  };
  EXPECT_THROW(
      scope_analyzer(empty_proto_scope, noop_loader), std::invalid_argument);

  Analyzer::Logical::Scope missing_body_proto;
  (*missing_body_proto.mutable_signals())["sig"].mutable_noop();
  EXPECT_THROW(
      scope_analyzer(missing_body_proto, noop_loader), std::invalid_argument);
}

TEST(ScopeTest, EvaluatesSharedSignalOncePerBarAndIsolatesSymbols) {
  auto shared_signal = std::make_unique<fake_analyzer>(
      [](stock::Symbol symbol, const trading_state&) {
        if (symbol == stock::NVDA) return decision{action::BUY, 0.85};
        return decision{action::SELL, 0.65};
      });
  fake_analyzer* shared_ptr = shared_signal.get();

  std::unordered_map<std::string, std::unique_ptr<analyzer>> signals;
  signals.emplace("shared", std::move(shared_signal));

  std::vector<decision> observed_decisions;
  auto body = std::make_unique<callback_analyzer>(
      [&observed_decisions](stock::Symbol symbol, const trading_state& data) {
        signal_reference_analyzer first_ref("shared");
        signal_reference_analyzer second_ref("shared");
        decision first = first_ref.analyze(symbol, data);
        decision second = second_ref.analyze(symbol, data);
        observed_decisions.push_back(first);
        observed_decisions.push_back(second);
        return second;
      });

  scope_analyzer scope(std::move(signals), std::move(body));
  trading_state state;

  decision nvda_result = scope.analyze(stock::NVDA, state);
  EXPECT_EQ(nvda_result.act, action::BUY);
  EXPECT_DOUBLE_EQ(nvda_result.confidence, 0.85);
  EXPECT_EQ(shared_ptr->total_calls(), 1);
  EXPECT_EQ(shared_ptr->call_count(stock::NVDA), 1);
  ASSERT_EQ(observed_decisions.size(), 2U);
  EXPECT_EQ(observed_decisions[0].act, action::BUY);
  EXPECT_EQ(observed_decisions[1].act, action::BUY);

  decision aapl_result = scope.analyze(stock::AAPL, state);
  EXPECT_EQ(aapl_result.act, action::SELL);
  EXPECT_DOUBLE_EQ(aapl_result.confidence, 0.65);
  EXPECT_EQ(shared_ptr->total_calls(), 2);
  EXPECT_EQ(shared_ptr->call_count(stock::NVDA), 1);
  EXPECT_EQ(shared_ptr->call_count(stock::AAPL), 1);
}

TEST(ScopeTest, EvaluatesSignalsInDeterministicTopologicalOrder) {
  std::vector<std::string> evaluation_order;
  auto make_recorder = [&evaluation_order](
                           std::string name,
                           decision output,
                           std::vector<std::string> reads = {}) {
    return std::make_unique<callback_analyzer>(
        [&evaluation_order,
         name = std::move(name),
         output,
         reads = std::move(reads)](
            stock::Symbol symbol, const trading_state& data) {
          for (const std::string& dependency : reads) {
            (void)signal_reference_analyzer(dependency).analyze(symbol, data);
          }
          evaluation_order.push_back(name);
          return output;
        });
  };

  // Independent roots: "m" and "z" (tie broken lexicographically: "m" < "z").
  // "a" depends on "z"; "b" depends on "m" and "a" (with duplicate "a" edge).
  std::unordered_map<std::string, std::unique_ptr<analyzer>> signals;
  signals.emplace("z", make_recorder("z", {action::HOLD, 0.1}));
  signals.emplace("m", make_recorder("m", {action::HOLD, 0.2}));
  signals.emplace("a", make_recorder("a", {action::BUY, 0.5}, {"z"}));
  signals.emplace("b", make_recorder("b", {action::BUY, 0.9}, {"m", "a"}));

  std::unordered_map<std::string, std::vector<std::string>> dependencies;
  dependencies["a"] = {"z"};
  dependencies["b"] = {"m", "a", "a"};

  scope_analyzer scope(
      std::move(signals),
      std::make_unique<signal_reference_analyzer>("b"),
      std::move(dependencies));

  trading_state state;
  decision result = scope.analyze(stock::NVDA, state);
  EXPECT_EQ(result.act, action::BUY);
  EXPECT_DOUBLE_EQ(result.confidence, 0.9);
  EXPECT_EQ(evaluation_order, (std::vector<std::string>{"m", "z", "a", "b"}));
}

TEST(ScopeTest, SupportsNestedScopeShadowingAndPreservesOuterFrame) {
  std::unordered_map<std::string, std::unique_ptr<analyzer>> inner_signals;
  inner_signals.emplace(
      "x", std::make_unique<fake_analyzer>(decision{action::HOLD, 0.2}));
  inner_signals.emplace(
      "from_outer", std::make_unique<signal_reference_analyzer>("y"));

  auto inner_body = std::make_unique<callback_analyzer>(
      [](stock::Symbol symbol, const trading_state& data) {
        decision inner_x = signal_reference_analyzer("x").analyze(symbol, data);
        decision outer_y =
            signal_reference_analyzer("from_outer").analyze(symbol, data);
        EXPECT_EQ(inner_x.act, action::HOLD);
        EXPECT_DOUBLE_EQ(inner_x.confidence, 0.2);
        EXPECT_EQ(outer_y.act, action::SELL);
        EXPECT_DOUBLE_EQ(outer_y.confidence, 0.4);
        return inner_x;
      });
  auto inner_scope = std::make_unique<scope_analyzer>(
      std::move(inner_signals), std::move(inner_body));

  std::vector<std::unique_ptr<analyzer>> outer_body_steps;
  outer_body_steps.push_back(std::move(inner_scope));
  outer_body_steps.push_back(std::make_unique<signal_reference_analyzer>("x"));

  std::unordered_map<std::string, std::unique_ptr<analyzer>> outer_signals;
  outer_signals.emplace(
      "x", std::make_unique<fake_analyzer>(decision{action::BUY, 0.9}));
  outer_signals.emplace(
      "y", std::make_unique<fake_analyzer>(decision{action::SELL, 0.4}));

  scope_analyzer outer_scope(
      std::move(outer_signals),
      std::make_unique<multi_child_analyzer>(std::move(outer_body_steps)));

  trading_state state;
  decision result = outer_scope.analyze(stock::NVDA, state);
  EXPECT_EQ(result.act, action::BUY);
  EXPECT_DOUBLE_EQ(result.confidence, 0.9);
  EXPECT_EQ(signal_cache::lookup(stock::NVDA, "x"), std::nullopt);
}

TEST(ScopeTest, ThrowsOnUnboundSignalReferenceAndCleansFrameOnException) {
  trading_state state;
  signal_reference_analyzer missing_ref("missing");
  EXPECT_THROW(
      (void)missing_ref.analyze(stock::NVDA, state), std::runtime_error);

  std::unordered_map<std::string, std::unique_ptr<analyzer>> signals;
  signals.emplace(
      "only_nvda", std::make_unique<fake_analyzer>(decision{action::BUY, 0.7}));
  auto cross_symbol_body = std::make_unique<callback_analyzer>(
      [](stock::Symbol, const trading_state& data) {
        return signal_reference_analyzer("only_nvda")
            .analyze(stock::AAPL, data);
      });
  scope_analyzer cross_symbol_scope(
      std::move(signals), std::move(cross_symbol_body));
  EXPECT_THROW(
      (void)cross_symbol_scope.analyze(stock::NVDA, state), std::runtime_error);

  std::unordered_map<std::string, std::unique_ptr<analyzer>> throwing_signals;
  throwing_signals.emplace(
      "sig", std::make_unique<fake_analyzer>(decision{action::BUY, 0.5}));
  auto throwing_body = std::make_unique<callback_analyzer>(
      [](stock::Symbol, const trading_state&) -> decision {
        throw std::runtime_error("body failure");
      });
  scope_analyzer throwing_scope(
      std::move(throwing_signals), std::move(throwing_body));
  EXPECT_THROW(
      (void)throwing_scope.analyze(stock::NVDA, state), std::runtime_error);
  EXPECT_EQ(signal_cache::lookup(stock::NVDA, "sig"), std::nullopt);
}

TEST(ScopeTest, RejectsCyclicDependenciesInDirectAndProtoConstructors) {
  {
    std::unordered_map<std::string, std::unique_ptr<analyzer>> signals;
    signals.emplace("a", std::make_unique<fake_analyzer>());
    std::unordered_map<std::string, std::vector<std::string>> deps;
    deps["a"] = {"a"};
    EXPECT_THROW(
        scope_analyzer(
            std::move(signals),
            std::make_unique<fake_analyzer>(),
            std::move(deps)),
        std::invalid_argument);
  }

  {
    std::unordered_map<std::string, std::unique_ptr<analyzer>> signals;
    signals.emplace("a", std::make_unique<fake_analyzer>());
    signals.emplace("b", std::make_unique<fake_analyzer>());
    std::unordered_map<std::string, std::vector<std::string>> deps;
    deps["a"] = {"b"};
    deps["b"] = {"a"};
    EXPECT_THROW(
        scope_analyzer(
            std::move(signals),
            std::make_unique<fake_analyzer>(),
            std::move(deps)),
        std::invalid_argument);
  }

  analyzer_loader test_loader =
      [&](const Analyzer& proto) -> std::unique_ptr<analyzer> {
    if (proto.type_case() == Analyzer::kLogical) {
      return load_logical_analyzer(proto.logical(), test_loader);
    }
    return std::make_unique<fake_analyzer>(decision{action::BUY, 0.75});
  };

  Analyzer::Logical::Scope proto_cycle;
  (*proto_cycle.mutable_signals())["a"] = make_signal_reference_proto("b");
  (*proto_cycle.mutable_signals())["b"] = make_signal_reference_proto("a");
  *proto_cycle.mutable_body() = make_signal_reference_proto("a");
  EXPECT_THROW(scope_analyzer(proto_cycle, test_loader), std::invalid_argument);

  // Inner Scope self-cycle must fail even when nested inside a Scope defining
  // the same name.
  Analyzer::Logical::Scope inner_self_cycle;
  (*inner_self_cycle.mutable_signals())["a"] = make_signal_reference_proto("a");
  *inner_self_cycle.mutable_body() = make_signal_reference_proto("a");
  EXPECT_THROW(
      scope_analyzer(inner_self_cycle, test_loader), std::invalid_argument);

  // Outer "a" references outer "b"; outer "b" uses an inner Scope that shadows
  // "a" with a leaf analyzer. This is acyclic and evaluates cleanly.
  Analyzer::Logical::Scope shadowed_acyclic;
  (*shadowed_acyclic.mutable_signals())["a"] = make_signal_reference_proto("b");
  Analyzer::Logical::Scope* inner_shadow =
      (*shadowed_acyclic.mutable_signals())["b"]
          .mutable_logical()
          ->mutable_scope();
  (*inner_shadow->mutable_signals())["a"].mutable_noop();
  *inner_shadow->mutable_body() = make_signal_reference_proto("a");
  *shadowed_acyclic.mutable_body() = make_signal_reference_proto("a");

  scope_analyzer loaded_shadowed(shadowed_acyclic, test_loader);
  trading_state state;
  decision shadowed_result = loaded_shadowed.analyze(stock::NVDA, state);
  EXPECT_EQ(shadowed_result.act, action::BUY);
  EXPECT_DOUBLE_EQ(shadowed_result.confidence, 0.75);
}

TEST(ScopeTest, LoadsScopeAndSignalReferenceViaLoadAnalyzerProto) {
  Analyzer proto;
  Analyzer::Logical::Scope* scope = proto.mutable_logical()->mutable_scope();
  (*scope->mutable_signals())["first"].mutable_noop();
  (*scope->mutable_signals())["second"] = make_signal_reference_proto("first");
  *scope->mutable_body() = make_signal_reference_proto("second");

  std::unique_ptr<analyzer> loaded = load_analyzer(proto);
  ASSERT_NE(loaded, nullptr);
  trading_state state;
  decision result = loaded->analyze(stock::NVDA, state);
  EXPECT_EQ(result.act, action::NO_ACTION);
  EXPECT_DOUBLE_EQ(result.confidence, 0.0);

  Analyzer unbound_proto = make_signal_reference_proto("missing");
  EXPECT_THROW((void)load_analyzer(unbound_proto), std::invalid_argument);

  Analyzer cyclic_proto;
  Analyzer::Logical::Scope* cyclic_scope =
      cyclic_proto.mutable_logical()->mutable_scope();
  (*cyclic_scope->mutable_signals())["a"] = make_signal_reference_proto("b");
  (*cyclic_scope->mutable_signals())["b"] = make_signal_reference_proto("a");
  *cyclic_scope->mutable_body() = make_signal_reference_proto("a");
  EXPECT_THROW((void)load_analyzer(cyclic_proto), std::invalid_argument);
}

TEST(
    ScopeTest,
    HandlesComplexShadowingDecisionMatchInSignalsAndSignalExceptions) {
  // 1. Outer Scope defines a, x. Middle Scope in outer.signals shadows a ->
  // SignalReference("x") and defines b -> SignalReference("a").
  {
    analyzer_loader test_loader =
        [&](const Analyzer& proto) -> std::unique_ptr<analyzer> {
      if (proto.type_case() == Analyzer::kLogical) {
        return load_logical_analyzer(proto.logical(), test_loader);
      }
      if (proto.type_case() == Analyzer::kHowling) {
        return std::make_unique<fake_analyzer>(
            decision{.act = action::SELL, .confidence = 0.42});
      }
      return std::make_unique<fake_analyzer>(
          decision{.act = action::BUY, .confidence = 0.88});
    };

    Analyzer::Logical::Scope outer;
    (*outer.mutable_signals())["a"].mutable_noop();
    (*outer.mutable_signals())["x"].mutable_howling();

    Analyzer::Logical::Scope* middle =
        (*outer.mutable_signals())["mid"].mutable_logical()->mutable_scope();
    (*middle->mutable_signals())["a"] = make_signal_reference_proto("x");
    (*middle->mutable_signals())["b"] = make_signal_reference_proto("a");
    *middle->mutable_body() = make_signal_reference_proto("b");

    Analyzer::Logical::Priority* body_priority =
        outer.mutable_body()->mutable_logical()->mutable_priority();
    *body_priority->add_children() = make_signal_reference_proto("mid");
    *body_priority->add_children() = make_signal_reference_proto("a");

    scope_analyzer scope(outer, test_loader);
    trading_state state;
    const decision result = scope.analyze(stock::NVDA, state);
    EXPECT_EQ(result.act, action::SELL);
    EXPECT_DOUBLE_EQ(result.confidence, 0.42);
  }

  // 2. Inner Scope inside Condition.DecisionMatch inside Scope.signals.
  {
    Analyzer root;
    Analyzer::Logical::Scope* outer = root.mutable_logical()->mutable_scope();
    (*outer->mutable_signals())["a"] = make_signal_reference_proto("cond_sig");

    Analyzer::Logical::Conditional* conditional =
        (*outer->mutable_signals())["cond_sig"]
            .mutable_logical()
            ->mutable_conditional();
    Analyzer::Logical::Condition::DecisionMatch* decision_match =
        conditional->mutable_condition()->mutable_decision();
    decision_match->add_actions(trading::HOLD);
    Analyzer::Logical::Scope* inner =
        decision_match->mutable_source()->mutable_logical()->mutable_scope();
    (*inner->mutable_signals())["a"].mutable_market_hours();
    (*inner->mutable_signals())["d"] = make_signal_reference_proto("a");
    *inner->mutable_body() = make_signal_reference_proto("d");

    conditional->mutable_then_analyzer()->mutable_market_hours();
    conditional->mutable_else_analyzer()->mutable_noop();
    *outer->mutable_body() = make_signal_reference_proto("a");

    std::unique_ptr<analyzer> loaded = load_analyzer(root);
    ASSERT_NE(loaded, nullptr);
    trading_state closed_state{};
    const decision result = loaded->analyze(stock::NVDA, closed_state);
    EXPECT_EQ(result.act, action::HOLD);
    EXPECT_DOUBLE_EQ(result.confidence, 1.0);
  }

  // 3. Exception thrown inside a Scope signal leaves signal_cache clean.
  {
    std::unordered_map<std::string, std::unique_ptr<analyzer>> inner_signals;
    inner_signals.emplace(
        "s1",
        std::make_unique<fake_analyzer>(
            decision{.act = action::BUY, .confidence = 0.7}));
    inner_signals.emplace(
        "s2_throws",
        std::make_unique<callback_analyzer>(
            [](stock::Symbol, const trading_state&) -> decision {
              throw std::runtime_error("signal failure");
            }));
    std::unordered_map<std::string, std::vector<std::string>>
        inner_dependencies;
    inner_dependencies["s2_throws"] = {"s1"};

    std::unique_ptr<scope_analyzer> inner_scope =
        std::make_unique<scope_analyzer>(
            std::move(inner_signals),
            std::make_unique<signal_reference_analyzer>("s1"),
            std::move(inner_dependencies));

    std::unordered_map<std::string, std::unique_ptr<analyzer>> outer_signals;
    outer_signals.emplace(
        "outer_signal",
        std::make_unique<fake_analyzer>(
            decision{.act = action::SELL, .confidence = 0.6}));
    outer_signals.emplace("nested", std::move(inner_scope));
    std::unordered_map<std::string, std::vector<std::string>>
        outer_dependencies;
    outer_dependencies["nested"] = {"outer_signal"};

    scope_analyzer outer_scope(
        std::move(outer_signals),
        std::make_unique<signal_reference_analyzer>("outer_signal"),
        std::move(outer_dependencies));

    trading_state state;
    EXPECT_THROW(
        (void)outer_scope.analyze(stock::NVDA, state), std::runtime_error);
    EXPECT_EQ(signal_cache::lookup(stock::NVDA, "s1"), std::nullopt);
    EXPECT_EQ(signal_cache::lookup(stock::NVDA, "outer_signal"), std::nullopt);

    std::unordered_map<std::string, std::unique_ptr<analyzer>> clean_signals;
    clean_signals.emplace(
        "s1",
        std::make_unique<fake_analyzer>(
            decision{.act = action::HOLD, .confidence = 0.25}));
    clean_signals.emplace(
        "outer_signal",
        std::make_unique<fake_analyzer>(
            decision{.act = action::BUY, .confidence = 0.95}));
    scope_analyzer clean_scope(
        std::move(clean_signals),
        std::make_unique<signal_reference_analyzer>("outer_signal"));
    const decision clean_result = clean_scope.analyze(stock::NVDA, state);
    EXPECT_EQ(clean_result.act, action::BUY);
    EXPECT_DOUBLE_EQ(clean_result.confidence, 0.95);
    EXPECT_EQ(signal_cache::lookup(stock::NVDA, "outer_signal"), std::nullopt);
  }
}

} // namespace
} // namespace howling::logical
