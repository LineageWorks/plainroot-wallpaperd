#pragma once

#include <string>
#include <vector>

namespace plainroot::wallpaperd::runtime {

std::string runtime_file(const char* suffix);
bool daemonize(std::string* error);

class PidFile final {
 public:
  bool create(std::string* error);
  ~PidFile();

 private:
  std::string path_;
  bool active_ = false;
};

class StatusFile final {
 public:
  bool publish(const std::string& config_path,
               const std::vector<std::string>& loaded_plugin_ids,
               std::string* error);
  void clear();
  ~StatusFile();

 private:
  std::string path_;
  bool published_ = false;
};

int reload_running_instance();
int status_running_instance();
int stop_running_instance();

}  // namespace plainroot::wallpaperd::runtime
