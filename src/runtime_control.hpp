#pragma once

#include <string>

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

int status_running_instance();
int stop_running_instance();

}  // namespace plainroot::wallpaperd::runtime
