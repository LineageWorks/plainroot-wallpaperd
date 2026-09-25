#include "../src/plugins/plugin_loader.hpp"

#include <cassert>
#include <string>

int main(int argc, char** argv) {
  assert(argc == 2);
  lattice::plugins::PluginRegistry registry;
  std::string error;
  assert(registry.load(argv[1], &error));
  assert(error.empty());
  assert(registry.size() == 1);
  const auto* module = registry.find("test-plugin");
  assert(module != nullptr);
  assert(module->descriptor().view_count == 1);
  assert(std::string(module->descriptor().views[0].id) == "test-view");

  auto instance = module->create(nullptr, &error);
  assert(instance != nullptr);
  assert(instance->view_count() == 1);

  assert(!registry.load(argv[1], &error));
  assert(error == "duplicate plugin id: test-plugin");
  return 0;
}
