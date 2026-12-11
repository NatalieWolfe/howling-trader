load("@rules_cc//cc:defs.bzl", "cc_test")

filegroup(
    name = "dashboards",
    srcs = glob(["dashboards/**"]),
    visibility = ["//visibility:public"],
)

filegroup(
    name = "provisioning",
    srcs = glob(["provisioning/**"]),
    visibility = ["//visibility:public"],
)

cc_test(
    name = "candlestick_dashboard_test",
    size = "small",
    srcs = ["candlestick_dashboard_test.cc"],
    data = [
        ":dashboards",
        ":provisioning",
    ],
    deps = [
        "//environment:runfiles",
        "//files",
        "//strings:json",
        "@googletest//:gtest_main",
        "@jsoncpp",
    ],
)
