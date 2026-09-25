#pragma once

#include "plugin_api.h"

#include <cstddef>
#include <memory>
#include <string>
#include <vector>

namespace lattice::plugins {

class PluginModule final {
 public:
  PluginModule() = default;
  PluginModule(const PluginModule&) = delete;
  PluginModule& operator=(const PluginModule&) = delete;
  PluginModule(PluginModule&& other) noexcept;
  PluginModule& operator=(PluginModule&& other) noexcept;
  ~PluginModule();

  static std::unique_ptr<PluginModule> load(const std::string& path,
                                             std::string* error);

  const std::string& path() const { return path_; }
  const lattice_plugin_descriptor_v1& descriptor() const { return *descriptor_; }
  void* create(std::string* error) const;

 private:
  PluginModule(void* handle, std::string path,
               const lattice_plugin_descriptor_v1* descriptor);
  void close();

  void* handle_ = nullptr;
  std::string path_;
  const lattice_plugin_descriptor_v1* descriptor_ = nullptr;
};

class PluginRegistry final {
 public:
  bool load(const std::string& path, std::string* error);
  std::size_t size() const { return modules_.size(); }
  const PluginModule* find(const std::string& id) const;

 private:
  std::vector<std::unique_ptr<PluginModule>> modules_;
};

}  // namespace lattice::plugins
