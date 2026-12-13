#include "google/protobuf/compiler/plugin.h"
#include "tooling/cc_proto_jsonrpc/code_generator.h"

int main(int argc, char* argv[]) {
  howling::cc_proto_jsonrpc::jsonrpc_code_generator generator;
  return google::protobuf::compiler::PluginMain(argc, argv, &generator);
}
