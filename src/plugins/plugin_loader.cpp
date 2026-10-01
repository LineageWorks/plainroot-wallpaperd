#include "plugin_loader.hpp"

#include <dlfcn.h>

#include <cstddef>
#include <cstring>
#include <string>
#include <utility>

namespace lattice::plugins {

namespace {

constexpr std::size_t descriptor_required_size =
    offsetof(lattice_plugin_descriptor_v1, destroy) + sizeof(void*);
constexpr std::size_t view_required_size =
    offsetof(lattice_plugin_view_v1, destroy) + sizeof(void*);

bool nonempty(const char* value) {
  return value != nullptr && value[0] != '\0';
}

bool validate_descriptor(const lattice_plugin_descriptor_v1* descriptor,
                         std::string* error) {
  if (descriptor == nullptr) {
    if (error != nullptr) *error = "plugin query returned a null descriptor";
    return false;
  }
  if (descriptor->abi_version != LATTICE_PLUGIN_ABI_VERSION) {
    if (error != nullptr) *error = "plugin ABI version is unsupported";
    return false;
  }
  if (descriptor->struct_size < descriptor_required_size) {
    if (error != nullptr) *error = "plugin descriptor is truncated";
    return false;
  }
  if (!nonempty(descriptor->id) || !nonempty(descriptor->name)) {
    if (error != nullptr) *error = "plugin descriptor requires id and name";
    return false;
  }
  if (descriptor->view_count != 0 && descriptor->views == nullptr) {
    if (error != nullptr) *error = "plugin views are missing";
    return false;
  }
  if (descriptor->create == nullptr || descriptor->destroy == nullptr) {
    if (error != nullptr) *error = "plugin create and destroy callbacks are required";
    return false;
  }
  for (uint32_t index = 0; index < descriptor->view_count; ++index) {
    const auto& view = descriptor->views[index];
    if (view.struct_size < view_required_size || !nonempty(view.id) ||
        view.create == nullptr || view.destroy == nullptr ||
        view.update == nullptr || view.render == nullptr ||
        view.surface_options.struct_size < sizeof(lattice_plugin_surface_options_v1) ||
        view.surface_options.layer > LATTICE_PLUGIN_LAYER_OVERLAY ||
        view.surface_options.keyboard_interactivity > 2) {
      if (error != nullptr) *error = "plugin view descriptor is invalid";
      return false;
    }
    for (uint32_t previous = 0; previous < index; ++previous) {
      if (std::strcmp(view.id, descriptor->views[previous].id) == 0) {
        if (error != nullptr) *error = "plugin view IDs must be unique";
        return false;
      }
    }
  }
  return true;
}

int emit_render_command(const lattice_plugin_render_context_v1* context,
                        const lattice_plugin_render_command_v1* command) {
  constexpr std::size_t required_command_size =
      offsetof(lattice_plugin_render_command_v1, font_size) + sizeof(float);
  constexpr std::size_t clip_command_size =
      offsetof(lattice_plugin_render_command_v1, clip_height) + sizeof(float);
  if (context == nullptr || command == nullptr || context->user_data == nullptr ||
      command->struct_size < required_command_size ||
      (command->type != LATTICE_PLUGIN_RENDER_CLEAR_COLOR &&
       command->type != LATTICE_PLUGIN_RENDER_RECTANGLE &&
       command->type != LATTICE_PLUGIN_RENDER_TEXT &&
       command->type != LATTICE_PLUGIN_RENDER_SPECTRUM_BARS))
    return 0;
  lattice::render::RenderCommand translated;
  translated.type = command->type == LATTICE_PLUGIN_RENDER_CLEAR_COLOR
                        ? lattice::render::CommandType::clear_color
                        : command->type == LATTICE_PLUGIN_RENDER_RECTANGLE
                              ? lattice::render::CommandType::rectangle
                              : command->type == LATTICE_PLUGIN_RENDER_TEXT
                                    ? lattice::render::CommandType::text
                                    : lattice::render::CommandType::spectrum_bars;
  translated.output_global = command->output_global;
  translated.surface_handle = command->surface_handle;
  for (std::size_t index = 0; index < translated.color.size(); ++index)
    translated.color[index] = command->color[index];
  translated.x = command->x;
  translated.y = command->y;
  translated.width = command->width;
  translated.height = command->height;
  translated.text = command->text != nullptr ? command->text : "";
  translated.font_size = command->font_size;
  if (command->struct_size >= clip_command_size && command->clip_enabled != 0) {
    translated.has_clip = true;
    translated.clip_x = command->clip_x;
    translated.clip_y = command->clip_y;
    translated.clip_width = command->clip_width;
    translated.clip_height = command->clip_height;
  }
  const std::size_t bars_size =
      offsetof(lattice_plugin_render_command_v1, spectrum_count) + sizeof(uint32_t);
  if (translated.type == lattice::render::CommandType::spectrum_bars &&
      command->struct_size >= bars_size && command->spectrum != nullptr &&
      command->bar_count > 0 && command->spectrum_count >= command->bar_count) {
    translated.bar_count = command->bar_count;
    translated.bar_channel = command->bar_channel;
    translated.bar_gap = command->bar_gap;
    translated.corner_radius = command->corner_radius;
    translated.spectrum.assign(command->spectrum,
                               command->spectrum + command->bar_count);
  }
  auto* commands = static_cast<lattice::render::RenderCommandList*>(
      context->user_data);
  return commands->emit(translated) ? 1 : 0;
}

}  // namespace

PluginModule::PluginModule(void* handle, std::string path,
                           const lattice_plugin_descriptor_v1* descriptor)
    : handle_(handle), path_(std::move(path)), descriptor_(descriptor) {}

PluginModule::PluginModule(PluginModule&& other) noexcept
    : handle_(other.handle_), path_(std::move(other.path_)),
      descriptor_(other.descriptor_) {
  other.handle_ = nullptr;
  other.descriptor_ = nullptr;
}

PluginModule& PluginModule::operator=(PluginModule&& other) noexcept {
  if (this == &other) return *this;
  close();
  handle_ = other.handle_;
  path_ = std::move(other.path_);
  descriptor_ = other.descriptor_;
  other.handle_ = nullptr;
  other.descriptor_ = nullptr;
  return *this;
}

PluginModule::~PluginModule() { close(); }

PluginInstance::PluginInstance(const PluginModule& module, void* instance)
    : module_(module), instance_(instance) {}

PluginInstance::~PluginInstance() {
  const auto& views = module_.descriptor().views;
  for (std::size_t index = views_.size(); index > 0; --index)
    views[index - 1].destroy(instance_, views_[index - 1]);
  module_.descriptor().destroy(instance_);
}

bool PluginInstance::configure(
    const std::map<std::string, std::string>& settings, std::string* error) {
  constexpr std::size_t max_setting_key_length = 256;
  constexpr std::size_t max_setting_value_length = 4096;
  for (const auto& [key, value] : settings) {
    if (key.empty() || key.size() > max_setting_key_length) {
      if (error != nullptr) *error = "plugin setting key must contain 1-256 characters";
      return false;
    }
    if (value.size() > max_setting_value_length) {
      if (error != nullptr)
        *error = "plugin setting '" + key + "' exceeds 4096 characters";
      return false;
    }
  }
  if (module_.descriptor().configure == nullptr) {
    if (!settings.empty() && error != nullptr)
      *error = "plugin does not accept configuration settings";
    return settings.empty();
  }
  std::vector<lattice_plugin_setting_v1> values;
  values.reserve(settings.size());
  for (const auto& [key, value] : settings)
    values.push_back({sizeof(lattice_plugin_setting_v1), key.c_str(), value.c_str()});
  if (module_.descriptor().configure(
          instance_, values.data(), static_cast<uint32_t>(values.size())) == 0) {
    if (error != nullptr)
      *error = "plugin '" + std::string(module_.descriptor().id) +
               "' rejected its configuration";
    return false;
  }
  return true;
}

bool PluginInstance::update(const lattice_plugin_frame_v1& frame,
                            std::string* error) {
  const auto& descriptor = module_.descriptor();
  for (std::size_t index = 0; index < views_.size(); ++index) {
    const auto& view = descriptor.views[index];
    view.update(instance_, views_[index], &frame);
  }
  return true;
}

bool PluginInstance::render(const lattice_plugin_frame_v1& frame,
                            render::RenderCommandList* commands,
                            std::string* error) {
  if (commands == nullptr) {
    if (error != nullptr) *error = "plugin render command list is null";
    return false;
  }
  const auto& descriptor = module_.descriptor();
  for (std::size_t index = 0; index < views_.size(); ++index) {
    const lattice_plugin_render_context_v1 context = {
        sizeof(lattice_plugin_render_context_v1), host_, &frame, nullptr, 0,
        commands, emit_render_command};
    if (descriptor.views[index].render(instance_, views_[index], &context) == 0) {
      if (error != nullptr)
        *error = "plugin view render failed: " + std::string(descriptor.views[index].id);
      return false;
    }
  }
  return true;
}

bool PluginInstance::create_views(const lattice_plugin_host_v1* host,
                                  std::string* error) {
  if (!views_.empty()) {
    if (error != nullptr) *error = "plugin views have already been created";
    return false;
  }
  const auto& descriptor = module_.descriptor();
  host_ = host;
  views_.reserve(descriptor.view_count);
  for (uint32_t index = 0; index < descriptor.view_count; ++index) {
    const lattice_plugin_view_context_v1 context = {
        sizeof(lattice_plugin_view_context_v1), host, descriptor.id,
        descriptor.views[index].id, &descriptor.views[index].surface_options};
    void* view = descriptor.views[index].create(instance_, &context);
    if (view == nullptr) {
      if (error != nullptr)
        *error = "plugin view creation failed: " +
                 std::string(descriptor.views[index].id);
      return false;
    }
    views_.push_back(view);
  }
  return true;
}

void PluginModule::close() {
  if (handle_ != nullptr) dlclose(handle_);
  handle_ = nullptr;
  descriptor_ = nullptr;
}

std::unique_ptr<PluginModule> PluginModule::load(const std::string& path,
                                                 std::string* error) {
  void* handle = dlopen(path.c_str(), RTLD_NOW | RTLD_LOCAL);
  if (handle == nullptr) {
    if (error != nullptr) *error = dlerror();
    return nullptr;
  }
  dlerror();
  auto query = reinterpret_cast<lattice_plugin_query_v1_fn>(
      dlsym(handle, "lattice_plugin_query_v1"));
  const char* symbol_error = dlerror();
  if (symbol_error != nullptr || query == nullptr) {
    if (error != nullptr)
      *error = symbol_error != nullptr ? symbol_error : "plugin query symbol is missing";
    dlclose(handle);
    return nullptr;
  }
  const auto* descriptor = query();
  if (!validate_descriptor(descriptor, error)) {
    dlclose(handle);
    return nullptr;
  }
  return std::unique_ptr<PluginModule>(
      new PluginModule(handle, path, descriptor));
}

std::unique_ptr<PluginInstance> PluginModule::create(
    const lattice_plugin_host_v1* host, std::string* error) const {
  void* instance = descriptor_->create(host);
  if (instance == nullptr && error != nullptr)
    *error = std::string("plugin instance creation failed for ") + descriptor_->id;
  if (instance == nullptr) return nullptr;
  return std::unique_ptr<PluginInstance>(new PluginInstance(*this, instance));
}

bool PluginRegistry::load(const std::string& path, std::string* error) {
  auto module = PluginModule::load(path, error);
  if (module == nullptr) return false;
  if (find(module->descriptor().id) != nullptr) {
    if (error != nullptr)
      *error = "duplicate plugin id: " + std::string(module->descriptor().id);
    return false;
  }
  modules_.push_back(std::move(module));
  return true;
}

const PluginModule* PluginRegistry::find(const std::string& id) const {
  for (const auto& module : modules_) {
    if (module->descriptor().id == id) return module.get();
  }
  return nullptr;
}

std::unique_ptr<PluginRuntime> PluginRuntime::prepare(
    const std::vector<config::PluginSpec>& plugins,
    const lattice_plugin_host_v1* host,
    std::string* error) {
  auto runtime = std::unique_ptr<PluginRuntime>(new PluginRuntime());
  for (const auto& plugin : plugins) {
    if (!runtime->registry_.load(plugin.path, error)) return nullptr;
  }
  runtime->instances_.reserve(runtime->registry_.modules().size());
  for (std::size_t index = 0; index < runtime->registry_.modules().size(); ++index) {
    const auto& module = runtime->registry_.modules()[index];
    auto instance = module->create(host, error);
    if (instance == nullptr) return nullptr;
    if (!instance->configure(plugins[index].settings, error)) return nullptr;
    if (!instance->create_views(host, error)) return nullptr;
    runtime->instances_.push_back(std::move(instance));
  }
  return runtime;
}

std::vector<std::string> PluginRuntime::plugin_ids() const {
  std::vector<std::string> result;
  result.reserve(registry_.modules().size());
  for (const auto& module : registry_.modules())
    result.emplace_back(module->descriptor().id);
  return result;
}

bool PluginRuntime::update(const lattice_plugin_frame_v1& frame,
                           std::string* error) {
  for (const auto& instance : instances_) {
    if (!instance->update(frame, error)) return false;
  }
  return true;
}

bool PluginRuntime::render(const lattice_plugin_frame_v1& frame,
                           render::RenderCommandList* commands,
                           std::string* error) {
  for (const auto& instance : instances_) {
    if (!instance->render(frame, commands, error)) return false;
  }
  return true;
}

}  // namespace lattice::plugins
