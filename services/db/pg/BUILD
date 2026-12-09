load("@rules_cc//cc:defs.bzl", "cc_library", "cc_test")

cc_library(
    name = "connection",
    srcs = ["connection.cc"],
    hdrs = ["connection.h"],
    visibility = [
        "//services/db:__pkg__",
        "//services/db/reader:__pkg__",
    ],
    deps = [
        ":connection_options",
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
        ":connection_options",
        "@googletest//:gtest_main",
    ],
)

cc_library(
    name = "connection_options",
    hdrs = ["connection_options.h"],
    visibility = [
        "//services/db:__pkg__",
        "//services/db/reader:__pkg__",
    ],
)

cc_library(
    name = "param_binder",
    srcs = ["param_binder.cc"],
    hdrs = ["param_binder.h"],
    visibility = ["//services/db/reader:__pkg__"],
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
    visibility = [
        "//services/db:__pkg__",
        "//services/db/reader:__pkg__",
    ],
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
    visibility = [
        "//services/db:__pkg__",
        "//services/db/reader:__pkg__",
    ],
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
