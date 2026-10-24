#include "runtime_control.hpp"

#include <plainroot/core/filesystem.hpp>

#include <cerrno>
#include <charconv>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <sstream>
#include <system_error>
#include <utility>
#include <vector>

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

struct RuntimeStatus {
  PidRecord process;
  std::string config_path;
  std::vector<std::string> loaded_plugin_ids;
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
  const std::string contents_text(contents.text());
  long value = 0;
  unsigned long long start_time = 0;
  const bool parsed =
      std::sscanf(contents_text.c_str(), "%ld %llu", &value, &start_time) >= 1;
  if (!parsed || value <= 0) return false;
  record->pid = static_cast<pid_t>(value);
  record->start_time = start_time;
  return true;
}

template <typename Integer>
bool parse_integer(const std::string& line, Integer* value) {
  if (line.empty()) return false;
  const auto result =
      std::from_chars(line.data(), line.data() + line.size(), *value);
  return result.ec == std::errc{} && result.ptr == line.data() + line.size();
}

template <typename Input>
bool read_line(Input& file, std::string* line) {
  return static_cast<bool>(std::getline(file, *line));
}

template <typename Input>
bool read_blob(Input& file, std::string* value, std::size_t maximum_size) {
  std::string length_line;
  std::size_t length = 0;
  if (!read_line(file, &length_line) ||
      !parse_integer(length_line, &length) || length > maximum_size)
    return false;
  value->assign(length, '\0');
  if (length != 0)
    file.read(value->data(), static_cast<std::streamsize>(length));
  char separator = '\0';
  return file && file.get(separator) && separator == '\n';
}

bool read_runtime_status(RuntimeStatus* status) {
  plainroot::core::filesystem::Buffer contents;
  if (plainroot::core::filesystem::read_bytes(
          runtime_file("status"), contents, {8 * 1024 * 1024}) !=
      PLAINROOT_CORE_FS_OK)
    return false;
  std::istringstream file{std::string(contents.text())};
  std::string line;
  if (!read_line(file, &line) || line != "plainroot-wallpaperd-status-v1" ||
      !read_line(file, &line) || !parse_integer(line, &status->process.pid) ||
      !read_line(file, &line) ||
      !parse_integer(line, &status->process.start_time) ||
      !read_blob(file, &status->config_path, 1024 * 1024))
    return false;

  std::size_t plugin_count = 0;
  if (!read_line(file, &line) || !parse_integer(line, &plugin_count) ||
      plugin_count > 1024)
    return false;
  status->loaded_plugin_ids.clear();
  status->loaded_plugin_ids.reserve(plugin_count);
  for (std::size_t index = 0; index < plugin_count; ++index) {
    std::string plugin_id;
    if (!read_blob(file, &plugin_id, 4096)) return false;
    status->loaded_plugin_ids.push_back(std::move(plugin_id));
  }
  return file.peek() == std::char_traits<char>::eof();
}

void append_line(std::string* output, const std::string& line) {
  output->append(line);
  output->push_back('\n');
}

void append_blob(std::string* output, const std::string& value) {
  append_line(output, std::to_string(value.size()));
  output->append(value);
  output->push_back('\n');
}

bool write_all(int fd, const char* data, std::size_t size) {
  while (size != 0) {
    const ssize_t written = write(fd, data, size);
    if (written <= 0) {
      if (written < 0 && errno == EINTR) continue;
      if (written == 0) errno = EIO;
      return false;
    }
    data += written;
    size -= static_cast<std::size_t>(written);
  }
  return true;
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
  std::remove(runtime_file("status").c_str());

  FILE* file = std::fopen(path_.c_str(), "w");
  if (file == nullptr) {
    if (error != nullptr) *error = "unable to create PID file: " + path_;
    return false;
  }
  unsigned long long start_time = 0;
  if (!process_start_time(getpid(), &start_time)) {
    std::fclose(file);
    std::remove(path_.c_str());
    if (error != nullptr) *error = "unable to determine process start time";
    return false;
  }
  const bool written =
      std::fprintf(file, "%ld %llu\n", static_cast<long>(getpid()),
                   start_time) >= 0;
  const bool closed = std::fclose(file) == 0;
  if (!written || !closed) {
    std::remove(path_.c_str());
    if (error != nullptr) *error = "unable to write PID file: " + path_;
    return false;
  }
  active_ = true;
  return true;
}

PidFile::~PidFile() {
  if (active_) {
    std::remove(path_.c_str());
    std::remove(runtime_file("status").c_str());
  }
}

bool StatusFile::publish(
    const std::string& config_path,
    const std::vector<std::string>& loaded_plugin_ids, std::string* error) {
  path_ = runtime_file("status");
  PidRecord process;
  process.pid = getpid();
  if (!process_start_time(process.pid, &process.start_time)) {
    if (error != nullptr) *error = "unable to determine process start time";
    clear();
    return false;
  }

  std::string contents;
  append_line(&contents, "plainroot-wallpaperd-status-v1");
  append_line(&contents, std::to_string(static_cast<long>(process.pid)));
  append_line(&contents, std::to_string(process.start_time));
  append_blob(&contents, config_path);
  append_line(&contents, std::to_string(loaded_plugin_ids.size()));
  for (const auto& plugin_id : loaded_plugin_ids)
    append_blob(&contents, plugin_id);

  std::string temporary_path = path_ + ".tmp.XXXXXX";
  std::vector<char> temporary_name(temporary_path.begin(), temporary_path.end());
  temporary_name.push_back('\0');
  const int fd = mkstemp(temporary_name.data());
  if (fd < 0) {
    if (error != nullptr)
      *error = "unable to create runtime status file: " +
               std::string(std::strerror(errno));
    clear();
    return false;
  }
  const std::string actual_temporary_path(temporary_name.data());
  bool success = write_all(fd, contents.data(), contents.size());
  if (success && fsync(fd) != 0) success = false;
  const int close_result = close(fd);
  if (close_result != 0) success = false;
  if (success && rename(actual_temporary_path.c_str(), path_.c_str()) != 0)
    success = false;
  if (!success) {
    const int saved_errno = errno;
    std::remove(actual_temporary_path.c_str());
    clear();
    if (error != nullptr)
      *error = "unable to write runtime status file: " +
               std::string(std::strerror(saved_errno));
    return false;
  }
  published_ = true;
  return true;
}

void StatusFile::clear() {
  const std::string path = path_.empty() ? runtime_file("status") : path_;
  std::remove(path.c_str());
  published_ = false;
}

StatusFile::~StatusFile() {
  if (published_) clear();
}

int reload_running_instance() {
  PidRecord record;
  if (!read_pid_record(&record)) {
    std::fprintf(stderr, "plainroot-wallpaperd: no running instance found\n");
    return 1;
  }
  const bool matches = process_matches(record);
  if (!matches || kill(record.pid, SIGHUP) != 0) {
    if (!matches || errno == ESRCH) {
      std::remove(runtime_file("pid").c_str());
      std::remove(runtime_file("status").c_str());
    }
    std::fprintf(stderr, "plainroot-wallpaperd: unable to reload running instance\n");
    return 1;
  }
  std::printf("plainroot-wallpaperd: reload requested\n");
  return 0;
}

int status_running_instance() {
  PidRecord process;
  if (read_pid_record(&process) && process_matches(process)) {
    std::printf("plainroot-wallpaperd is running (pid %ld)\n",
                static_cast<long>(process.pid));
    RuntimeStatus status;
    if (read_runtime_status(&status) && status.process.pid == process.pid &&
        status.process.start_time == process.start_time) {
      std::printf("active config: %s\n",
                  status.config_path.empty() ? "<built-in defaults>"
                                             : status.config_path.c_str());
      if (status.loaded_plugin_ids.empty()) {
        std::puts("loaded plugins: none");
      } else {
        std::printf("loaded plugins (%zu):\n",
                    status.loaded_plugin_ids.size());
        for (const auto& plugin_id : status.loaded_plugin_ids)
          std::printf("  - %s\n", plugin_id.c_str());
      }
    } else {
      std::puts("active config: <status unavailable; daemon may be starting>");
      std::puts("loaded plugins: <unavailable>");
    }
    return 0;
  }
  std::remove(runtime_file("pid").c_str());
  std::remove(runtime_file("status").c_str());
  std::puts("plainroot-wallpaperd is not running");
  return 3;
}

int stop_running_instance() {
  PidRecord record;
  if (!read_pid_record(&record) || !process_matches(record)) {
    std::remove(runtime_file("pid").c_str());
    std::remove(runtime_file("status").c_str());
    std::puts("plainroot-wallpaperd is not running");
    return 0;
  }
  if (kill(record.pid, SIGTERM) != 0) {
    std::fprintf(stderr, "plainroot-wallpaperd: unable to stop process %ld\n",
                 static_cast<long>(record.pid));
    return 1;
  }
  for (int attempt = 0; attempt < 100; ++attempt) {
    if (!process_matches(record) ||
        access(runtime_file("pid").c_str(), F_OK) != 0) {
      std::remove(runtime_file("pid").c_str());
      std::remove(runtime_file("status").c_str());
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
