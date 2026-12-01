load("@rules_cc//cc:defs.bzl", "cc_library", "cc_test")

cc_library(
    name = "reader_db",
    hdrs = ["reader_db.h"],
    visibility = ["//visibility:public"],
    deps = [
        "//containers:resource_pool",
        "//services:service_base",
    ],
)

cc_library(
    name = "mock_reader_db",
    testonly = True,
    hdrs = ["mock_reader_db.h"],
    visibility = ["//visibility:public"],
    deps = [
        ":reader_db",
        "@googletest//:gtest",
    ],
)

cc_test(
    name = "reader_db_pool_test",
    srcs = ["reader_db_pool_test.cc"],
    deps = [
        ":mock_reader_db",
        ":reader_db",
        "@googletest//:gtest_main",
    ],
)
