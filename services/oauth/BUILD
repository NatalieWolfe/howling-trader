load("@rules_cc//cc:defs.bzl", "cc_binary", "cc_library", "cc_test")
load("//infrastructure:containers.bzl", "package_binary")

cc_library(
    name = "auth_checker",
    srcs = ["auth_checker.cc"],
    hdrs = ["auth_checker.h"],
    deps = [
        ":errors",
        ":notification",
        "//api/schwab:oauth",
        "//services:authenticate",
        "//services:database",
        "//services/db/schema:auth_token",
        "@abseil-cpp//absl/log",
    ],
)

cc_test(
    name = "auth_checker_test",
    size = "small",
    srcs = ["auth_checker_test.cc"],
    deps = [
        ":auth_checker",
        ":errors",
        "//api/schwab:oauth",
        "//services:mock_database",
        "//services:mock_token_refresher",
        "//services/db/schema:auth_token",
        "@googletest//:gtest_main",
    ],
)

cc_library(
    name = "auth_client",
    srcs = ["auth_client.cc"],
    hdrs = ["auth_client.h"],
    visibility = ["//services:__subpackages__"],
    deps = [
        "//services:security",
        "//services/oauth/proto:auth_service_cc_grpc",
        "//services/registry",
        "@grpc//:grpc++",
    ],
)

cc_test(
    name = "auth_client_test",
    srcs = ["auth_client_test.cc"],
    deps = [
        ":auth_client",
        "//services:mock_security",
        "//services/registry",
        "//services/security:register",
        "@googletest//:gtest_main",
        "@grpc//:grpc++",
    ],
)

cc_test(
    name = "auth_service_integration_test",
    srcs = ["auth_service_integration_test.cc"],
    deps = [
        ":auth_service",
        "//net:test_tls_cert",
        "//services:mock_database",
        "//services/db/schema:auth_token",
        "//services/oauth/proto:auth_service_cc_grpc",
        "@googletest//:gtest_main",
        "@grpc//:grpc++",
    ],
)

cc_binary(
    name = "auth_refresh",
    srcs = ["auth_refresh.cc"],
    deps = [
        ":auth_checker",
        ":notification",
        "//api/schwab:configuration",
        "//api/schwab:connect",
        "//api/schwab:oauth",
        "//environment:init",
        "//net:connect",
        "//services:authenticate",
        "//services:database",
        "//services/db:register",
        "//services/registry",
        "//services:security",
        "//services/security:register",
        "//time:conversion",
        "@abseil-cpp//absl/flags:flag",
        "@abseil-cpp//absl/log",
        "@abseil-cpp//absl/time",
        "@jsoncpp",
    ],
)

package_binary(
    name = "auth_refresh_image",
    image_name = "howling-auth-refresh",
    binary = ":auth_refresh",
    visibility = ["//infrastructure:visibility"],
)

cc_library(
    name = "auth_service",
    srcs = ["auth_service.cc"],
    hdrs = ["auth_service.h"],
    deps = [
        ":notification",
        "//api/schwab:configuration",
        "//api/schwab:oauth",
        "//services:database",
        "//services:security",
        "//services/db/schema:auth_token",
        "//services/oauth/proto:auth_service_cc_grpc",
        "@abseil-cpp//absl/flags:flag",
        "@abseil-cpp//absl/log",
        "@abseil-cpp//absl/strings",
        "@grpc//:grpc++",
    ],
)

cc_test(
    name = "auth_service_test",
    srcs = ["auth_service_test.cc"],
    deps = [
        ":auth_service",
        ":telegram_server_fake",
        "//services:mock_database",
        "//services:mock_security",
        "//services/db/schema:auth_token",
        "//services/oauth/proto:auth_service_cc_grpc",
        "@abseil-cpp//absl/flags:flag",
        "@abseil-cpp//absl/flags:reflection",
        "@googletest//:gtest_main",
        "@grpc//:grpc++",
    ],
)

cc_library(
    name = "errors",
    hdrs = ["errors.h"],
    visibility = ["//visibility:public"],
)

cc_library(
    name = "mock_auth_service",
    testonly = True,
    hdrs = ["mock_auth_service.h"],
    visibility = ["//visibility:public"],
    deps = [
        "//services/oauth/proto:auth_service_cc_grpc",
        "@googletest//:gtest",
        "@grpc//:grpc++",
    ],
)

cc_library(
    name = "mock_oauth_exchanger",
    testonly = True,
    hdrs = ["mock_oauth_exchanger.h"],
    visibility = ["//visibility:public"],
    deps = [
        ":oauth_exchanger",
        "//api/schwab:oauth",
        "//net:connect",
        "@googletest//:gtest",
    ],
)

cc_library(
    name = "notification",
    srcs = ["notification.cc"],
    hdrs = ["notification.h"],
    visibility = ["//visibility:public"],
    deps = [
        "//net:connect",
        "//net:url",
        "//strings:format",
        "//strings:json",
        "@abseil-cpp//absl/flags:flag",
        "@abseil-cpp//absl/log",
        "@boost.asio",
        "@boost.beast",
        "@jsoncpp",
    ],
)

cc_test(
    name = "notification_test",
    srcs = ["notification_test.cc"],
    deps = [
        ":notification",
        ":telegram_server_fake",
        "//strings:json",
        "@abseil-cpp//absl/flags:flag",
        "@googletest//:gtest_main",
    ],
)

cc_library(
    name = "oauth_exchanger",
    hdrs = ["oauth_exchanger.h"],
    visibility = ["//visibility:public"],
    deps = [
        "//api/schwab:oauth",
        "//net:connect",
    ],
)

cc_library(
    name = "oauth_exchanger_impl",
    srcs = ["oauth_exchanger_impl.cc"],
    hdrs = ["oauth_exchanger_impl.h"],
    visibility = ["//visibility:public"],
    deps = [
        ":oauth_exchanger",
        "//api/schwab:oauth",
        "//net:connect",
    ],
)

cc_library(
    name = "oauth_http_service",
    srcs = ["oauth_http_service.cc"],
    hdrs = ["oauth_http_service.h"],
    deps = [
        ":notification",
        ":oauth_exchanger",
        ":oauth_exchanger_impl",
        "//api:schwab",
        "//api/schwab:oauth",
        "//net:connect",
        "//services:database",
        "//services:security",
        "//services/db/schema:auth_token",
        "@abseil-cpp//absl/log",
        "@boost.asio",
        "@boost.beast",
        "@boost.url",
    ],
)

cc_test(
    name = "oauth_http_service_test",
    srcs = ["oauth_http_service_test.cc"],
    deps = [
        ":mock_auth_service",
        ":mock_oauth_exchanger",
        ":oauth_http_service",
        ":telegram_server_fake",
        "//services:authenticate",
        "//services:authenticate_test_utils",
        "//services:mock_database",
        "//services:mock_security",
        "//services:mock_token_refresher",
        "//strings:json",
        "@abseil-cpp//absl/flags:flag",
        "@abseil-cpp//absl/flags:reflection",
        "@abseil-cpp//absl/time",
        "@googletest//:gtest_main",
        "@jsoncpp",
    ],
)

cc_library(
    name = "oauth_server",
    srcs = ["oauth_server.cc"],
    hdrs = ["oauth_server.h"],
    deps = [
        ":auth_service",
        ":oauth_exchanger_impl",
        ":oauth_http_service",
        ":telegram_poller",
        "//services:database",
        "//services:grpc_shutdown",
        "//services:security",
        "//services/security:certificate_bundle",
        "//signaling:cancellation",
        "@abseil-cpp//absl/flags:flag",
        "@abseil-cpp//absl/log",
        "@boost.asio",
        "@grpc//:grpc++",
    ],
)

cc_test(
    name = "oauth_server_test",
    size = "small",
    srcs = ["oauth_server_test.cc"],
    deps = [
        ":oauth_server",
        ":telegram_server_fake",
        "//net:test_tls_cert",
        "//services:mock_database",
        "//services:mock_security",
        "//services/security:certificate_bundle",
        "//signaling:cancellation",
        "//signaling:signal_handler",
        "@abseil-cpp//absl/flags:flag",
        "@abseil-cpp//absl/flags:reflection",
        "@boost.asio",
        "@boost.beast",
        "@googletest//:gtest_main",
    ],
)

cc_binary(
    name = "server",
    srcs = ["server.cc"],
    deps = [
        ":notification",
        ":oauth_server",
        "//api/schwab:configuration",
        "//environment:init",
        "//services:database",
        "//services:security",
        "//services/db:register",
        "//services/registry",
        "//services/security:register",
        "//signaling:cancellation",
        "@abseil-cpp//absl/flags:flag",
        "@abseil-cpp//absl/log",
    ],
)

package_binary(
    name = "server_image",
    image_name = "howling-auth-service",
    binary = ":server",
    visibility = ["//infrastructure:visibility"],
)

cc_library(
    name = "telegram_poller",
    srcs = ["telegram_poller.cc"],
    hdrs = ["telegram_poller.h"],
    deps = [
        ":auth_service",
        ":notification",
        "//api/schwab:configuration",
        "//api/schwab:oauth",
        "//functional:retry",
        "//services:database",
        "//signaling:cancellation",
        "//strings:json",
        "//strings:trim",
        "@abseil-cpp//absl/flags:flag",
        "@abseil-cpp//absl/log",
        "@boost.asio",
        "@boost.beast",
        "@jsoncpp",
        "@openssl//:crypto",
        "@openssl//:ssl",
    ],
)

cc_test(
    name = "telegram_poller_test",
    size = "small",
    srcs = ["telegram_poller_test.cc"],
    deps = [
        ":telegram_poller",
        ":telegram_server_fake",
        "//api/schwab:configuration",
        "//logs/testing:log_capture",
        "//services:mock_database",
        "//signaling:cancellation",
        "//strings:format",
        "//strings:json",
        "@abseil-cpp//absl/flags:flag",
        "@abseil-cpp//absl/flags:reflection",
        "@googletest//:gtest_main",
        "@jsoncpp",
    ],
)

cc_library(
    name = "telegram_server_fake",
    testonly = True,
    srcs = ["telegram_server_fake.cc"],
    hdrs = ["telegram_server_fake.h"],
    visibility = ["//visibility:public"],
    deps = [
        "//net:test_tls_cert",
        "@abseil-cpp//absl/flags:flag",
        "@boost.asio",
        "@boost.beast",
    ],
)
