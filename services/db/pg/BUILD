load("@rules_cc//cc:defs.bzl", "cc_library", "cc_test")

cc_library(
    name = "connection",
    srcs = ["connection.cc"],
    hdrs = ["connection.h"],
    deps = [
        "@abseil-cpp//absl/log",
        "@postgres//:libpq",
    ],
)

cc_test(
    name = "connection_test",
    size = "small",
    srcs = ["connection_test.cc"],
    deps = [
        ":connection",
        "@googletest//:gtest_main",
    ],
)

cc_library(
    name = "param_binder",
    srcs = ["param_binder.cc"],
    hdrs = ["param_binder.h"],
    deps = [
        ":types",
        "@postgres//:libpq",
    ],
)

cc_test(
    name = "param_binder_test",
    size = "small",
    srcs = ["param_binder_test.cc"],
    deps = [
        ":param_binder",
        ":types",
        "@googletest//:gtest_main",
    ],
)

cc_library(
    name = "query",
    srcs = ["query.cc"],
    hdrs = ["query.h"],
    deps = [
        ":connection",
        ":param_binder",
        ":types",
        "@postgres//:libpq",
    ],
)

cc_test(
    name = "query_test",
    size = "small",
    srcs = ["query_test.cc"],
    deps = [
        ":connection",
        ":param_binder",
        ":query",
        "@googletest//:gtest_main",
        "@postgres//:libpq",
    ],
)

cc_library(
    name = "types",
    srcs = ["types.cc"],
    hdrs = ["types.h"],
    deps = ["@abseil-cpp//absl/strings"],
)

cc_test(
    name = "types_test",
    size = "small",
    srcs = ["types_test.cc"],
    deps = [
        ":types",
        "@googletest//:gtest_main",
    ],
)
