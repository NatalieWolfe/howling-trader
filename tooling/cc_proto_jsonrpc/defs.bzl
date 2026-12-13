"""Bazel rule and macro for generating C++ ProtoJSON converters and schemas."""

load("@protobuf//bazel/common:proto_info.bzl", "ProtoInfo")
load("@rules_cc//cc:defs.bzl", "cc_library")

def _proto_import_path(proto_file, proto_info):
    root = proto_info.proto_source_root
    if root and root != ".":
        prefix = root + "/"
        if proto_file.path.startswith(prefix):
            return proto_file.path[len(prefix):]
    return proto_file.short_path

def _strip_proto_suffix(path):
    if path.endswith(".proto"):
        return path[:-len(".proto")]
    if path.endswith(".protodevel"):
        return path[:-len(".protodevel")]
    return path

def _cc_proto_jsonrpc_gen_impl(ctx):
    suffix = ".jsonrpc.pb" if ctx.attr.mode == "converter" else ".schema.pb"
    pkg_prefix = ctx.label.package + "/" if ctx.label.package else ""

    headers = []
    sources = []
    direct_import_paths = []
    proto_paths = {}
    transitive_sources = []

    for src in ctx.attr.srcs:
        proto_info = src[ProtoInfo]
        transitive_sources.append(proto_info.transitive_sources)
        for proto_path in proto_info.transitive_proto_path.to_list():
            proto_paths[proto_path] = True
        for proto_file in proto_info.direct_sources:
            import_path = _proto_import_path(proto_file, proto_info)
            direct_import_paths.append(import_path)
            rel_path = import_path
            if pkg_prefix and rel_path.startswith(pkg_prefix):
                rel_path = rel_path[len(pkg_prefix):]
            stem = _strip_proto_suffix(rel_path)
            headers.append(ctx.actions.declare_file(stem + suffix + ".h"))
            sources.append(ctx.actions.declare_file(stem + suffix + ".cc"))

    outputs = headers + sources
    args = ctx.actions.args()
    args.add("--plugin=protoc-gen-jsonrpc=" + ctx.executable._plugin.path)
    args.add("--jsonrpc_out=" + ctx.attr.mode + ":" + ctx.bin_dir.path)
    for proto_path in sorted(proto_paths.keys()):
        args.add("-I" + proto_path)
    args.add_all(direct_import_paths)

    ctx.actions.run(
        inputs = depset(transitive = transitive_sources),
        outputs = outputs,
        executable = ctx.executable._protoc,
        tools = [ctx.executable._plugin],
        arguments = [args],
        mnemonic = "ProtocGenJsonRpc",
        progress_message = "Generating C++ ProtoJSON {} files for {}".format(
            ctx.attr.mode,
            ctx.label,
        ),
    )

    return [
        DefaultInfo(files = depset(outputs)),
        OutputGroupInfo(
            hdrs = depset(headers),
            srcs = depset(sources),
        ),
    ]

_cc_proto_jsonrpc_gen = rule(
    implementation = _cc_proto_jsonrpc_gen_impl,
    attrs = {
        "srcs": attr.label_list(
            mandatory = True,
            providers = [ProtoInfo],
        ),
        "mode": attr.string(
            mandatory = True,
            values = ["converter", "schema"],
        ),
        "_protoc": attr.label(
            default = Label("@protobuf//:protoc"),
            executable = True,
            cfg = "exec",
        ),
        "_plugin": attr.label(
            default = Label("//tooling/cc_proto_jsonrpc:protoc_gen_jsonrpc"),
            executable = True,
            cfg = "exec",
        ),
    },
)

def cc_proto_jsonrpc(name, srcs, deps = [], visibility = None, **kwargs):
    """Generates C++ ProtoJSON converter (`:name`) and schema (`:name_schema`) targets.

    Args:
      name: Base name for the generated converter `cc_library` target. A
        companion `:<name>_schema` `cc_library` target is also created.
      srcs: `proto_library` target(s) to generate code from.
      deps: Corresponding `cc_proto_library` target(s) for `srcs`.
      visibility: Visibility applied to `:<name>` and `:<name>_schema`.
      **kwargs: Additional common arguments forwarded to `cc_library` (e.g.
        `testonly`, `tags`).
    """
    gen_kwargs = {}
    if "testonly" in kwargs:
        gen_kwargs["testonly"] = kwargs["testonly"]
    if "tags" in kwargs:
        gen_kwargs["tags"] = kwargs["tags"]

    converter_gen = name + "_gen"
    converter_hdrs = name + "_hdrs"
    converter_srcs = name + "_srcs"

    _cc_proto_jsonrpc_gen(
        name = converter_gen,
        srcs = srcs,
        mode = "converter",
        visibility = ["//visibility:private"],
        **gen_kwargs
    )
    native.filegroup(
        name = converter_hdrs,
        srcs = [":" + converter_gen],
        output_group = "hdrs",
        visibility = ["//visibility:private"],
        **gen_kwargs
    )
    native.filegroup(
        name = converter_srcs,
        srcs = [":" + converter_gen],
        output_group = "srcs",
        visibility = ["//visibility:private"],
        **gen_kwargs
    )
    cc_library(
        name = name,
        srcs = [":" + converter_srcs],
        hdrs = [":" + converter_hdrs],
        deps = deps + [
            "//strings:json",
            "@abseil-cpp//absl/status",
            "@jsoncpp",
            "@protobuf//src/google/protobuf/json:json",
        ],
        visibility = visibility,
        **kwargs
    )

    schema_name = name + "_schema"
    schema_gen = schema_name + "_gen"
    schema_hdrs = schema_name + "_hdrs"
    schema_srcs = schema_name + "_srcs"

    _cc_proto_jsonrpc_gen(
        name = schema_gen,
        srcs = srcs,
        mode = "schema",
        visibility = ["//visibility:private"],
        **gen_kwargs
    )
    native.filegroup(
        name = schema_hdrs,
        srcs = [":" + schema_gen],
        output_group = "hdrs",
        visibility = ["//visibility:private"],
        **gen_kwargs
    )
    native.filegroup(
        name = schema_srcs,
        srcs = [":" + schema_gen],
        output_group = "srcs",
        visibility = ["//visibility:private"],
        **gen_kwargs
    )
    cc_library(
        name = schema_name,
        srcs = [":" + schema_srcs],
        hdrs = [":" + schema_hdrs],
        deps = deps + [
            "//strings:json",
            "@jsoncpp",
        ],
        visibility = visibility,
        **kwargs
    )
