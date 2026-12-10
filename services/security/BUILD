load("@rules_cc//cc:defs.bzl", "cc_library", "cc_test")

cc_library(
    name = "bao_client",
    srcs = ["bao_client.cc"],
    hdrs = ["bao_client.h"],
    visibility = ["//visibility:public"],
    deps = [
        ":certificate_bundle",
        "//files",
        "//functional:retry",
        "//net:connect",
        "//net:request",
        "//net:url",
        "//services:security",
        "//strings:json",
        "//time:conversion",
        "@abseil-cpp//absl/flags:flag",
        "@abseil-cpp//absl/log",
        "@abseil-cpp//absl/strings",
        "@abseil-cpp//absl/time",
        "@boost.asio",
        "@boost.beast",
        "@boost.url",
        "@jsoncpp",
    ],
)

cc_test(
    name = "bao_client_test",
    srcs = ["bao_client_test.cc"],
    deps = [
        ":bao_client",
        ":bao_server_fake",
        ":certificate_bundle",
        "//functional:retry",
        "//strings:json",
        "@abseil-cpp//absl/flags:flag",
        "@abseil-cpp//absl/flags:reflection",
        "@abseil-cpp//absl/time",
        "@googletest//:gtest_main",
    ],
)

cc_library(
    name = "bao_server_fake",
    testonly = True,
    srcs = ["bao_server_fake.cc"],
    hdrs = ["bao_server_fake.h"],
    visibility = ["//visibility:public"],
    deps = [
        ":bao_client",
        "//net:test_tls_cert",
        "//strings:json",
        "@abseil-cpp//absl/flags:flag",
        "@abseil-cpp//absl/strings",
        "@boost.asio",
        "@boost.beast",
        "@jsoncpp",
    ],
)

cc_test(
    name = "bao_server_fake_test",
    size = "small",
    srcs = ["bao_server_fake_test.cc"],
    deps = [
        ":bao_server_fake",
        "//strings:json",
        "@boost.asio",
        "@boost.beast",
        "@googletest//:gtest_main",
        "@jsoncpp",
        "@openssl//:crypto",
        "@openssl//:ssl",
    ],
)

cc_library(
    name = "certificate_bundle",
    hdrs = ["certificate_bundle.h"],
    visibility = ["//services:__subpackages__"],
)

cc_library(
    name = "register",
    srcs = ["register.cc"],
    hdrs = ["register.h"],
    visibility = ["//visibility:public"],
    deps = [
        ":bao_client",
        "//services/registry:register_service",
        "//time:conversion",
        "@abseil-cpp//absl/flags:flag",
        "@abseil-cpp//absl/log",
        "@abseil-cpp//absl/time",
    ],
)
