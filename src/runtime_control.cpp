#include "runtime_control.hpp"

#include <plainroot/core/filesystem.hpp>

#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <sstream>
#include <string>

#include <fcntl.h>
#include <signal.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

namespace plainroot::wallpaperd::runtime {
namespace {

struct PidRecord {
  pid_t pid = 0;
  unsigned long long start_time = 0;
};

bool process_start_time(pid_t pid, unsigned long long* start_time) {
  std::ifstream file("/proc/" + std::to_string(pid) + "/stat");
  std::string stat;
  if (!file || !std::getline(file, stat)) return false;
  const auto command_end = stat.rfind(')');
  if (command_end == std::string::npos) return false;
  std::istringstream fields(stat.substr(command_end + 2));
  char state = 0;
  if (!(fields >> state)) return false;
  for (int field = 4; field <= 22; ++field) {
    unsigned long long value = 0;
    if (!(fields >> value)) return false;
    if (field == 22) *start_time = value;
  }
  return true;
}

bool process_is_wallpaperd(pid_t pid) {
  std::ifstream file("/proc/" + std::to_string(pid) + "/cmdline",
                     std::ios::binary);
  std::string command;
  if (!file || !std::getline(file, command, '\0')) return false;
  return command.find("plainroot-wallpaperd") != std::string::npos;
}

bool process_matches(const PidRecord& record) {
  if (record.pid <= 0 || (kill(record.pid, 0) != 0 && errno != EPERM))
    return false;
  unsigned long long current_start_time = 0;
  if (record.start_time != 0)
    return process_start_time(record.pid, &current_start_time) &&
           current_start_time == record.start_time;
  return process_is_wallpaperd(record.pid);
}

bool read_pid_record(PidRecord* record) {
  plainroot::core::filesystem::Buffer contents;
  if (plainroot::core::filesystem::read_bytes(
          runtime_file("pid"), contents, {256}) != PLAINROOT_CORE_FS_OK)
    return false;
  const std::string text(contents.text());
  long pid = 0;
  unsigned long long start_time = 0;
  if (std::sscanf(text.c_str(), "%ld %llu", &pid, &start_time) < 1 || pid <= 0)
    return false;
  record->pid = static_cast<pid_t>(pid);
  record->start_time = start_time;
  return true;
}

void remove_stale_pid_file() {
  PidRecord record;
  if (!read_pid_record(&record) || !process_matches(record))
    std::remove(runtime_file("pid").c_str());
}

}  // namespace

std::string runtime_file(const char* suffix) {
  const char* runtime_directory = std::getenv("XDG_RUNTIME_DIR");
  const std::string directory =
      runtime_directory != nullptr && runtime_directory[0] != '\0'
          ? runtime_directory
          : "/tmp";
  std::string instance_suffix;
  const char* instance = std::getenv("PLAINROOT_WALLPAPERD_INSTANCE_ID");
  if (instance != nullptr && instance[0] != '\0') {
    instance_suffix = ".";
    for (const unsigned char character : std::string(instance)) {
      const bool safe = (character >= 'a' && character <= 'z') ||
                        (character >= 'A' && character <= 'Z') ||
                        (character >= '0' && character <= '9') ||
                        character == '_' || character == '-';
      instance_suffix.push_back(safe ? static_cast<char>(character) : '_');
    }
  }
  return directory + "/plainroot-wallpaperd" + instance_suffix + "." + suffix;
}

bool daemonize(std::string* error) {
  const pid_t first_fork = fork();
  if (first_fork < 0) {
    if (error != nullptr) *error = "unable to detach: fork failed";
    return false;
  }
  if (first_fork > 0) std::exit(0);
  if (setsid() < 0) {
    if (error != nullptr) *error = "unable to detach: setsid failed";
    return false;
  }
  const pid_t second_fork = fork();
  if (second_fork < 0) {
    if (error != nullptr) *error = "unable to detach: second fork failed";
    return false;
  }
  if (second_fork > 0) std::exit(0);
  umask(0);
  if (chdir("/") != 0) {
    if (error != nullptr) *error = "unable to detach: chdir failed";
    return false;
  }
  const int input = open("/dev/null", O_RDONLY);
  const std::string log_path = runtime_file("log");
  const int log = open(log_path.c_str(), O_WRONLY | O_CREAT | O_APPEND, 0600);
  if (input < 0 || log < 0 || dup2(input, STDIN_FILENO) < 0 ||
      dup2(log, STDOUT_FILENO) < 0 || dup2(log, STDERR_FILENO) < 0) {
    if (error != nullptr)
      *error = "unable to detach: standard stream setup failed";
    return false;
  }
  close(input);
  close(log);
  return true;
}

bool PidFile::create(std::string* error) {
  path_ = runtime_file("pid");
  PidRecord existing;
  if (read_pid_record(&existing)) {
    if (process_matches(existing)) {
      if (error != nullptr) *error = "plainroot-wallpaperd is already running";
      return false;
    }
    std::remove(path_.c_str());
  }

  unsigned long long start_time = 0;
  if (!process_start_time(getpid(), &start_time)) {
    if (error != nullptr) *error = "unable to determine process start time";
    return false;
  }
  const std::string contents = std::to_string(static_cast<long>(getpid())) +
                               " " + std::to_string(start_time) + "\n";
  int32_t native_error = 0;
  if (plainroot::core::filesystem::write_utf8(path_, contents, {},
                                               &native_error) !=
      PLAINROOT_CORE_FS_OK) {
    if (error != nullptr) {
      *error = "unable to write PID file: " + path_;
      if (native_error != 0)
        *error += ": " + std::string(std::strerror(native_error));
    }
    return false;
  }
  active_ = true;
  return true;
}

PidFile::~PidFile() {
  if (!active_) return;
  PidRecord record;
  if (read_pid_record(&record) && record.pid == getpid())
    std::remove(path_.c_str());
}

int status_running_instance() {
  PidRecord record;
  if (read_pid_record(&record) && process_matches(record)) {
    std::printf("plainroot-wallpaperd is running (pid %ld)\n",
                static_cast<long>(record.pid));
    return 0;
  }
  remove_stale_pid_file();
  std::puts("plainroot-wallpaperd is not running");
  return 3;
}

int stop_running_instance() {
  PidRecord record;
  if (!read_pid_record(&record) || !process_matches(record)) {
    remove_stale_pid_file();
    std::puts("plainroot-wallpaperd is not running");
    return 0;
  }
  if (kill(record.pid, SIGTERM) != 0) {
    std::fprintf(stderr, "plainroot-wallpaperd: unable to stop process %ld\n",
                 static_cast<long>(record.pid));
    return 1;
  }
  for (int attempt = 0; attempt < 100; ++attempt) {
    if (!process_matches(record)) {
      remove_stale_pid_file();
      std::printf("plainroot-wallpaperd stopped (pid %ld)\n",
                  static_cast<long>(record.pid));
      return 0;
    }
    usleep(20'000);
  }
  std::fprintf(stderr, "plainroot-wallpaperd: process %ld did not stop\n",
               static_cast<long>(record.pid));
  return 1;
}

}  // namespace plainroot::wallpaperd::runtime
