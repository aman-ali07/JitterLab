#include <gtest/gtest.h>

#include <arpa/inet.h>
#include <netinet/in.h>
#include <signal.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

#include <cerrno>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#ifndef JITTERLAB_BINARY_PATH
#define JITTERLAB_BINARY_PATH "/tmp/opencode/lane-f/jitterlab"
#endif

namespace {

const char* binary_path() { return JITTERLAB_BINARY_PATH; }

struct ProcessResult {
  bool exited = false;
  int exit_code = -1;
  int term_signal = 0;
  bool timed_out = false;
  std::string out;
  std::string err;
};

std::string read_all_fd(int fd) {
  std::string data;
  char buffer[4096];
  while (true) {
    const ssize_t n = read(fd, buffer, sizeof(buffer));
    if (n > 0) {
      data.append(buffer, static_cast<std::size_t>(n));
    } else if (n == 0) {
      break;
    } else if (errno == EINTR) {
      continue;
    } else {
      break;
    }
  }
  return data;
}

class Child {
 public:
  Child() = default;
  ~Child() { cleanup(); }

  Child(const Child&) = delete;
  Child& operator=(const Child&) = delete;
  Child(Child&& other) noexcept
      : pid_(other.pid_), out_fd_(other.out_fd_), err_fd_(other.err_fd_) {
    other.pid_ = -1;
    other.out_fd_ = -1;
    other.err_fd_ = -1;
  }
  Child& operator=(Child&& other) noexcept {
    if (this != &other) {
      cleanup();
      pid_ = other.pid_;
      out_fd_ = other.out_fd_;
      err_fd_ = other.err_fd_;
      other.pid_ = -1;
      other.out_fd_ = -1;
      other.err_fd_ = -1;
    }
    return *this;
  }

  static Child spawn(const std::vector<std::string>& args, const std::string& cwd = "") {
    Child child;
    int out_pipe[2] = {-1, -1};
    int err_pipe[2] = {-1, -1};
    if (pipe(out_pipe) != 0) {
      return child;
    }
    if (pipe(err_pipe) != 0) {
      close(out_pipe[0]);
      close(out_pipe[1]);
      return child;
    }

    std::vector<std::string> full;
    full.push_back(binary_path());
    full.insert(full.end(), args.begin(), args.end());
    std::vector<char*> argv;
    argv.reserve(full.size() + 1);
    for (auto& arg : full) {
      argv.push_back(const_cast<char*>(arg.c_str()));
    }
    argv.push_back(nullptr);

    const pid_t pid = fork();
    if (pid == 0) {
      if (!cwd.empty() && chdir(cwd.c_str()) != 0) {
        _exit(127);
      }
      if (dup2(out_pipe[1], STDOUT_FILENO) < 0 || dup2(err_pipe[1], STDERR_FILENO) < 0) {
        _exit(127);
      }
      close(out_pipe[0]);
      close(out_pipe[1]);
      close(err_pipe[0]);
      close(err_pipe[1]);
      execv(argv[0], argv.data());
      _exit(127);
    }
    close(out_pipe[1]);
    close(err_pipe[1]);
    if (pid < 0) {
      close(out_pipe[0]);
      close(err_pipe[0]);
      return child;
    }
    child.pid_ = pid;
    child.out_fd_ = out_pipe[0];
    child.err_fd_ = err_pipe[0];
    return child;
  }

  bool valid() const { return pid_ > 0; }

  bool send_signal(int sig) const {
    if (pid_ <= 0) {
      return false;
    }
    return kill(pid_, sig) == 0;
  }

  ProcessResult wait_for(int timeout_ms) {
    ProcessResult result;
    if (pid_ <= 0) {
      return result;
    }
    int status = 0;
    const auto deadline =
        std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
    while (true) {
      const pid_t waited = waitpid(pid_, &status, WNOHANG);
      if (waited == pid_) {
        result.exited = true;
        break;
      }
      if (waited < 0 && errno != EINTR) {
        break;
      }
      if (std::chrono::steady_clock::now() >= deadline) {
        kill(pid_, SIGKILL);
        while (waitpid(pid_, &status, 0) < 0 && errno == EINTR) {
        }
        result.exited = true;
        result.timed_out = true;
        break;
      }
      std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    result.out = read_all_fd(out_fd_);
    result.err = read_all_fd(err_fd_);
    close(out_fd_);
    close(err_fd_);
    out_fd_ = -1;
    err_fd_ = -1;
    pid_ = -1;
    if (result.exited && !result.timed_out) {
      if (WIFEXITED(status)) {
        result.exit_code = WEXITSTATUS(status);
      } else if (WIFSIGNALED(status)) {
        result.term_signal = WTERMSIG(status);
      }
    }
    return result;
  }

 private:
  void cleanup() {
    if (pid_ > 0) {
      kill(pid_, SIGKILL);
      int status = 0;
      while (waitpid(pid_, &status, 0) < 0 && errno == EINTR) {
      }
      pid_ = -1;
    }
    if (out_fd_ >= 0) {
      close(out_fd_);
      out_fd_ = -1;
    }
    if (err_fd_ >= 0) {
      close(err_fd_);
      err_fd_ = -1;
    }
  }

  pid_t pid_ = -1;
  int out_fd_ = -1;
  int err_fd_ = -1;
};

ProcessResult run_cli_args(const std::vector<std::string>& args, int timeout_ms = 15000,
                           const std::string& cwd = "") {
  Child child = Child::spawn(args, cwd);
  if (!child.valid()) {
    ProcessResult failed;
    failed.err = "failed to spawn jitterlab binary";
    return failed;
  }
  return child.wait_for(timeout_ms);
}

std::string describe(const std::vector<std::string>& args, const ProcessResult& result) {
  std::ostringstream out;
  out << "args:";
  for (const auto& arg : args) {
    out << ' ' << arg;
  }
  out << " | timed_out=" << (result.timed_out ? "true" : "false")
      << " exit=" << result.exit_code << " signal=" << result.term_signal
      << " stderr='" << result.err << "'";
  return out.str();
}

class TempDir {
 public:
  TempDir() {
    mkdir("/tmp/opencode", 0777);
    char tmpl[] = "/tmp/opencode/cli-test-XXXXXX";
    char* made = mkdtemp(tmpl);
    if (made != nullptr) {
      path_ = made;
    }
  }
  ~TempDir() {
    if (!path_.empty()) {
      std::error_code ec;
      std::filesystem::remove_all(path_, ec);
    }
  }
  TempDir(const TempDir&) = delete;
  TempDir& operator=(const TempDir&) = delete;

  const std::string& path() const { return path_; }
  std::string file(const std::string& name) const { return path_ + "/" + name; }

 private:
  std::string path_;
};

std::string read_file(const std::string& path) {
  std::ifstream in(path, std::ios::binary);
  std::ostringstream content;
  content << in.rdbuf();
  return content.str();
}

bool write_file(const std::string& path, const std::string& content) {
  std::ofstream out(path, std::ios::binary);
  out << content;
  return static_cast<bool>(out);
}

bool path_exists(const std::string& path) {
  struct stat info {};
  return stat(path.c_str(), &info) == 0;
}

// Human-readable CLI output must be ASCII-only and at most 79 columns per line.
void expect_ascii_within_width(const std::string& text, const std::string& context) {
  std::istringstream in(text);
  std::string line;
  int line_number = 0;
  while (std::getline(in, line)) {
    ++line_number;
    EXPECT_LE(line.size(), 79u) << context << " line " << line_number << ": " << line;
    for (const char ch : line) {
      const unsigned char byte = static_cast<unsigned char>(ch);
      EXPECT_TRUE(byte >= 0x20 && byte <= 0x7e)
          << context << " line " << line_number << " has non-ASCII/control byte: " << line;
    }
  }
}

// Replaces the string value of the first occurrence of a JSON key (whitespace-insensitive
// around ':' and the quotes). Used only to craft an incomplete-status fixture from a real report.
bool replace_json_string_value(std::string* json, const std::string& key,
                               const std::string& new_value) {
  const std::string quoted_key = "\"" + key + "\"";
  const std::size_t key_pos = json->find(quoted_key);
  if (key_pos == std::string::npos) {
    return false;
  }
  const std::size_t colon = json->find(':', key_pos + quoted_key.size());
  if (colon == std::string::npos) {
    return false;
  }
  const std::size_t open_quote = json->find('"', colon + 1);
  if (open_quote == std::string::npos) {
    return false;
  }
  const std::size_t close_quote = json->find('"', open_quote + 1);
  if (close_quote == std::string::npos) {
    return false;
  }
  json->replace(open_quote + 1, close_quote - open_quote - 1, new_value);
  return true;
}

// Extracts the string value of the first occurrence of a JSON key.
bool json_string_value(const std::string& json, const std::string& key, std::string* out) {
  const std::string quoted_key = "\"" + key + "\"";
  const std::size_t key_pos = json.find(quoted_key);
  if (key_pos == std::string::npos) {
    return false;
  }
  const std::size_t colon = json.find(':', key_pos + quoted_key.size());
  if (colon == std::string::npos) {
    return false;
  }
  const std::size_t open_quote = json.find('"', colon + 1);
  if (open_quote == std::string::npos) {
    return false;
  }
  const std::size_t close_quote = json.find('"', open_quote + 1);
  if (close_quote == std::string::npos) {
    return false;
  }
  *out = json.substr(open_quote + 1, close_quote - open_quote - 1);
  return true;
}

// Keeps a bound UDP socket open so standalone senders have a real loopback destination.
class UdpPortHolder {
 public:
  UdpPortHolder() {
    fd_ = socket(AF_INET, SOCK_DGRAM, 0);
    if (fd_ < 0) {
      return;
    }
    sockaddr_in addr {};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = 0;
    if (bind(fd_, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0) {
      return;
    }
    socklen_t len = sizeof(addr);
    if (getsockname(fd_, reinterpret_cast<sockaddr*>(&addr), &len) == 0) {
      port_ = ntohs(addr.sin_port);
    }
  }
  ~UdpPortHolder() {
    if (fd_ >= 0) {
      close(fd_);
    }
  }
  UdpPortHolder(const UdpPortHolder&) = delete;
  UdpPortHolder& operator=(const UdpPortHolder&) = delete;

  std::uint16_t port() const { return port_; }

 private:
  int fd_ = -1;
  std::uint16_t port_ = 0;
};

std::uint16_t free_udp_port() {
  UdpPortHolder holder;
  return holder.port();
}

}  // namespace

// never-seen-red
TEST(Cli, RequiredAndDefaults) {
  const std::vector<std::vector<std::string>> invalid_cases = {
      {},
      {"no-such-command"},
      {"-x"},
      {"--help", "extra"},
      {"help", "extra"},
      // Removed short aliases and `help` command are usage errors.
      {"-h"},
      {"-V"},
      {"help"},
      {"sender", "-h"},
      {"sender", "help"},
      {"receiver", "-h"},
      {"benchmark", "-h"},
      {"report", "-h"},
      {"sender", "--version"},
      {"benchmark", "--help", "extra"},
      {"report", "--help", "extra"},
      // sender: missing required, unknown, bad values, duplicates
      {"sender"},
      {"sender", "--port", "9000"},
      {"sender", "--rate", "50"},
      {"sender", "--port", "9000", "--rate", "50", "--bogus", "1"},
      {"sender", "--port", "0", "--rate", "50"},
      {"sender", "--port", "65536", "--rate", "50"},
      {"sender", "--port", "9000", "--rate", "0"},
      {"sender", "--port", "9000", "--rate", "100001"},
      {"sender", "--port", "9000", "--rate", "-50"},
      {"sender", "--port", "9000", "--rate", "50", "--duration", "0"},
      {"sender", "--port", "9000", "--rate", "50", "--duration", "601"},
      {"sender", "--port", "9000", "--rate", "50", "--duration", "1s"},
      {"sender", "--port", "9000", "--rate", "100000", "--duration", "101"},
      {"sender", "--port", "9000", "--rate", "50", "--payload", "1429"},
      {"sender", "--port", "9000", "--rate", "50", "--loss", "-1"},
      {"sender", "--port", "9000", "--rate", "50", "--loss", "5.555"},
      {"sender", "--port", "9000", "--rate", "50", "--seed", "18446744073709551616"},
      {"sender", "--port", "9000", "--rate", "50", "--session-id", "0"},
      {"sender", "--port", "9000", "--rate", "50", "--seed", "1", "--seed", "2"},
      {"sender", "--port", "9000", "--rate", "50", "--seed", "1", "--seed", "1"},
      {"sender", "--port", "9000", "--rate", "50", "extra"},
      {"sender", "--port=9000", "--rate", "50"},
      {"sender", "--host", "999.999.999.999", "--port", "45553", "--rate", "10", "--duration",
       "1"},
      {"sender", "--host", "", "--port", "45553", "--rate", "10", "--duration", "1"},
      {"sender", "--host", "localhost", "--port", "45553", "--rate", "10", "--duration", "1"},
      {"sender", "--host", "192.0.2.10", "--port", "45553", "--rate", "10", "--duration", "1"},
      {"sender", "--host", "::1", "--port", "45553", "--rate", "10", "--duration", "1"},
      // receiver
      {"receiver"},
      {"receiver", "--port"},
      {"receiver", "--bind", "", "--port", "9000"},
      {"receiver", "--bind", "not-an-ip", "--port", "9000"},
      {"receiver", "--bind", "999.999.999.999", "--port", "9000"},
      {"receiver", "--bind", "localhost", "--port", "9000"},
      {"receiver", "--bind", "0.0.0.0", "--port", "9000"},
      {"receiver", "--bind", "192.168.1.10", "--port", "9000"},
      {"receiver", "--bind", "::1", "--port", "9000"},
      {"receiver", "--port", "9000", "--playout-delay", "40"},
      {"receiver", "--port", "9000", "--playout-delay", "60001", "--rate", "50"},
      {"receiver", "--port", "9000", "--playout-delay", "40", "--rate", "0"},
      {"receiver", "--port", "9000", "--buffer-capacity", "0"},
      {"receiver", "--port", "9000", "--buffer-capacity", "1048577"},
      {"receiver", "--port", "9000", "--duration", "0"},
      {"receiver", "--port", "9000", "--session-id", "0"},
      {"receiver", "--port", "9000", "--session-id", "1", "--session-id", "1"},
      {"receiver", "--port", "9000", "--rx-workers", "2"},
      // benchmark: numeric strictness, ranges, duplicates, unknown/not-belonging flags
      {"benchmark", "--loss", "5.555"},
      {"benchmark", "--loss", "100.01"},
      {"benchmark", "--loss", "-0.5"},
      {"benchmark", "--loss", "5."},
      {"benchmark", "--loss", ".5"},
      {"benchmark", "--loss", "5.0x"},
      {"benchmark", "--loss", " 5"},
      {"benchmark", "--loss", "1e1"},
      {"benchmark", "--loss", "+5"},
      {"benchmark", "--reorder", "1.234"},
      {"benchmark", "--burst-loss", "101"},
      {"benchmark", "--rate", "0"},
      {"benchmark", "--rate", "100001"},
      {"benchmark", "--rate", "-1"},
      {"benchmark", "--duration", "0"},
      {"benchmark", "--duration", "601"},
      {"benchmark", "--rate", "100000", "--duration", "101"},
      {"benchmark", "--payload", "1429"},
      {"benchmark", "--payload", "-1"},
      {"benchmark", "--delay", "60001"},
      {"benchmark", "--delay", "-1"},
      {"benchmark", "--jitter", "60001"},
      {"benchmark", "--playout-delay", "60001"},
      {"benchmark", "--playout-delay", "-1"},
      {"benchmark", "--buffer-capacity", "0"},
      {"benchmark", "--buffer-capacity", "1048577"},
      {"benchmark", "--burst-length", "0"},
      {"benchmark", "--burst-length", "1001"},
      {"benchmark", "--loss", "1", "--loss", "2"},
      {"benchmark", "--loss", "5", "--loss", "5"},
      {"benchmark", "--rx-workers", "2"},
      {"benchmark", "--session-id", "1"},
      {"benchmark", "--session-id", "0"},
      {"benchmark", "--loss"},
      {"benchmark", "--loss", "--rate", "50"},
      {"benchmark", "--"},
      {"benchmark", "--loss=5"},
      {"benchmark", "--help=1"},
      {"benchmark", "extra"},
      {"benchmark", "--json-out", ""},
      {"benchmark", "--csv-out", ""},
      // report
      {"report"},
      {"report", "--input", "x", "--format", "xml"},
      {"report", "--input", "a", "--input", "b"},
      {"report", "--input", "a", "--input", "a"},
      {"report", "--input", "a", "--format", "table", "--format", "table"},
      {"report", "--input", "a", "--compare"},
      {"report", "--", "--input", "a"},
  };

  for (const auto& args : invalid_cases) {
    SCOPED_TRACE(describe(args, ProcessResult{}));
    const ProcessResult result = run_cli_args(args, 5000);
    EXPECT_FALSE(result.timed_out) << describe(args, result);
    EXPECT_EQ(result.exit_code, 1) << describe(args, result);
    EXPECT_FALSE(result.err.empty()) << describe(args, result);
    EXPECT_TRUE(result.out.empty()) << describe(args, result);
  }

  for (const std::vector<std::string>& args :
       std::vector<std::vector<std::string>>{{"--help"}}) {
    SCOPED_TRACE(describe(args, ProcessResult{}));
    const ProcessResult result = run_cli_args(args, 5000);
    EXPECT_FALSE(result.timed_out) << describe(args, result);
    EXPECT_EQ(result.exit_code, 0) << describe(args, result);
    EXPECT_TRUE(result.err.empty()) << describe(args, result);
    expect_ascii_within_width(result.out, "global help");
    for (const char* needle : {"sender", "receiver", "benchmark", "report", "127.0.0.1",
                               "--playout-delay", "--json-out", "--csv-out", "--compare",
                               "--duration", "--session-id", "results.json", "100000",
                               "130", "143", "Exit codes"}) {
      EXPECT_NE(result.out.find(needle), std::string::npos)
          << "help missing '" << needle << "'";
    }
  }

  for (const std::vector<std::string>& args : std::vector<std::vector<std::string>>{
           {"--version"}}) {
    SCOPED_TRACE(describe(args, ProcessResult{}));
    const ProcessResult result = run_cli_args(args, 5000);
    EXPECT_FALSE(result.timed_out) << describe(args, result);
    EXPECT_EQ(result.exit_code, 0) << describe(args, result);
    EXPECT_TRUE(result.err.empty()) << describe(args, result);
    EXPECT_EQ(result.out, "jitterlab 1.0.0\n") << describe(args, result);
  }

  struct CommandHelpCase {
    std::string command;
    std::string flag;
  };
  for (const CommandHelpCase& help_case : std::vector<CommandHelpCase>{
           {"sender", "--host"}, {"receiver", "--bind"}, {"benchmark", "--json-out"},
           {"report", "--input"}}) {
    const std::vector<std::string> args = {help_case.command, "--help"};
    SCOPED_TRACE(describe(args, ProcessResult{}));
    const ProcessResult result = run_cli_args(args, 5000);
    EXPECT_FALSE(result.timed_out) << describe(args, result);
    EXPECT_EQ(result.exit_code, 0) << describe(args, result);
    EXPECT_TRUE(result.err.empty()) << describe(args, result);
    expect_ascii_within_width(result.out, help_case.command + " help");
    EXPECT_NE(result.out.find("jitterlab " + help_case.command), std::string::npos)
        << describe(args, result);
    EXPECT_NE(result.out.find(help_case.flag), std::string::npos) << describe(args, result);
  }

  // --json-out and --csv-out resolving to the same file is a usage error: no run, no files.
  TempDir dir;
  ASSERT_FALSE(dir.path().empty());
  const std::string same_path = dir.file("same.out");
  const ProcessResult same_exact =
      run_cli_args({"benchmark", "--duration", "1", "--rate", "20", "--json-out", same_path,
                    "--csv-out", same_path},
                   5000);
  EXPECT_EQ(same_exact.exit_code, 1) << describe({}, same_exact);
  EXPECT_FALSE(same_exact.err.empty());
  EXPECT_FALSE(path_exists(same_path));

  const std::string normalized_a = dir.file("same_norm.out");
  const std::string normalized_b = dir.path() + "/./same_norm.out";
  const ProcessResult same_normalized =
      run_cli_args({"benchmark", "--duration", "1", "--rate", "20", "--json-out", normalized_a,
                    "--csv-out", normalized_b},
                   5000);
  EXPECT_EQ(same_normalized.exit_code, 1) << describe({}, same_normalized);
  EXPECT_FALSE(same_normalized.err.empty());
  EXPECT_FALSE(path_exists(normalized_a));

  // Empty output paths are usage errors before any run starts.
  const std::string json_attempt = dir.file("empty-json-attempt.json");
  const ProcessResult empty_json = run_cli_args(
      {"benchmark", "--duration", "1", "--rate", "20", "--json-out", ""}, 5000);
  EXPECT_EQ(empty_json.exit_code, 1) << describe({}, empty_json);
  EXPECT_FALSE(empty_json.err.empty());
  const ProcessResult empty_csv =
      run_cli_args({"benchmark", "--duration", "1", "--rate", "20", "--json-out",
                    json_attempt, "--csv-out", ""},
                   5000);
  EXPECT_EQ(empty_csv.exit_code, 1) << describe({}, empty_csv);
  EXPECT_FALSE(empty_csv.err.empty());
  EXPECT_FALSE(path_exists(json_attempt));
}

// never-seen-red
TEST(Cli, FourPrdCommandsFinite) {
  TempDir dir;
  ASSERT_FALSE(dir.path().empty());

  const std::uint16_t port = free_udp_port();
  ASSERT_NE(port, 0);
  Child receiver = Child::spawn({"receiver", "--port", std::to_string(port), "--duration", "2",
                                 "--playout-delay", "40", "--rate", "50"});
  ASSERT_TRUE(receiver.valid());
  std::this_thread::sleep_for(std::chrono::milliseconds(200));
  Child sender = Child::spawn({"sender", "--host", "127.0.0.1", "--port", std::to_string(port),
                               "--rate", "50", "--duration", "1", "--session-id", "424242"});
  ASSERT_TRUE(sender.valid());
  const ProcessResult sender_result = sender.wait_for(8000);
  const ProcessResult receiver_result = receiver.wait_for(8000);
  EXPECT_FALSE(sender_result.timed_out) << describe({}, sender_result);
  EXPECT_FALSE(receiver_result.timed_out) << describe({}, receiver_result);
  EXPECT_EQ(sender_result.exit_code, 0) << describe({}, sender_result);
  EXPECT_EQ(receiver_result.exit_code, 0) << describe({}, receiver_result);
  EXPECT_NE(sender_result.out.find("424242"), std::string::npos) << sender_result.out;
  EXPECT_NE(sender_result.out.find("offered"), std::string::npos) << sender_result.out;
  EXPECT_NE(sender_result.out.find("planned_reorder_eligible_pairs"), std::string::npos)
      << sender_result.out;
  expect_ascii_within_width(sender_result.out, "sender summary");
  EXPECT_NE(receiver_result.out.find("valid_datagrams"), std::string::npos)
      << receiver_result.out;
  EXPECT_NE(receiver_result.out.find("invalid_total"), std::string::npos)
      << receiver_result.out;
  EXPECT_EQ(receiver_result.out.find("invalid_session"), std::string::npos)
      << receiver_result.out;
  EXPECT_NE(receiver_result.out.find("delivered_out_of_order"), std::string::npos)
      << receiver_result.out;
  EXPECT_NE(receiver_result.out.find("ordered_delivery_ratio"), std::string::npos)
      << receiver_result.out;
  EXPECT_NE(receiver_result.out.find("stop_reason: completed"), std::string::npos)
      << receiver_result.out;
  EXPECT_EQ(receiver_result.out.find("wire_loss_ratio"), std::string::npos)
      << receiver_result.out;
  EXPECT_EQ(receiver_result.out.find("loss ratio"), std::string::npos)
      << receiver_result.out;
  expect_ascii_within_width(receiver_result.out, "receiver summary");

  const std::string raw_json = dir.file("raw.json");
  const std::string raw_csv = dir.file("raw.csv");
  const ProcessResult raw =
      run_cli_args({"benchmark", "--loss", "5", "--jitter", "20", "--duration", "1", "--rate",
                    "200", "--seed", "7", "--json-out", raw_json, "--csv-out", raw_csv},
                   20000);
  EXPECT_FALSE(raw.timed_out) << describe({}, raw);
  EXPECT_EQ(raw.exit_code, 0) << describe({}, raw);
  EXPECT_TRUE(path_exists(raw_json));
  EXPECT_TRUE(path_exists(raw_csv));
  EXPECT_FALSE(read_file(raw_json).empty());

  const ProcessResult report_json =
      run_cli_args({"report", "--input", raw_json, "--format", "json"});
  EXPECT_EQ(report_json.exit_code, 0) << describe({}, report_json);
  EXPECT_NE(report_json.out.find("jitterlab.benchmark"), std::string::npos);

  const ProcessResult report_table = run_cli_args({"report", "--input", raw_json});
  EXPECT_EQ(report_table.exit_code, 0) << describe({}, report_table);
  EXPECT_FALSE(report_table.out.empty());

  const ProcessResult report_csv =
      run_cli_args({"report", "--input", raw_json, "--format", "csv"});
  EXPECT_EQ(report_csv.exit_code, 0) << describe({}, report_csv);
  EXPECT_NE(report_csv.out.find("schema_version,status"), std::string::npos)
      << report_csv.out;

  const std::string buffered_json = dir.file("buffered.json");
  const ProcessResult buffered =
      run_cli_args({"benchmark", "--loss", "5", "--jitter", "20", "--duration", "1", "--rate",
                    "200", "--seed", "7", "--payload", "256", "--playout-delay", "40",
                    "--json-out", buffered_json},
                   20000);
  EXPECT_FALSE(buffered.timed_out) << describe({}, buffered);
  EXPECT_EQ(buffered.exit_code, 0) << describe({}, buffered);
  EXPECT_TRUE(path_exists(buffered_json));

  const ProcessResult compare_table =
      run_cli_args({"report", "--input", buffered_json, "--compare", raw_json});
  EXPECT_EQ(compare_table.exit_code, 0) << describe({}, compare_table);
  EXPECT_FALSE(compare_table.out.empty());

  const ProcessResult compare_json = run_cli_args(
      {"report", "--input", buffered_json, "--compare", raw_json, "--format", "json"});
  EXPECT_EQ(compare_json.exit_code, 0) << describe({}, compare_json);
  EXPECT_NE(compare_json.out.find("jitterlab.comparison"), std::string::npos);
  EXPECT_NE(compare_json.out.find("\"deltas\""), std::string::npos);

  // Self-comparison (--input == --compare) is allowed and yields zero deltas.
  const ProcessResult self_compare =
      run_cli_args({"report", "--input", raw_json, "--compare", raw_json});
  EXPECT_EQ(self_compare.exit_code, 0) << describe({}, self_compare);
  EXPECT_FALSE(self_compare.out.empty());

  const std::string seed8_json = dir.file("seed8.json");
  const ProcessResult seed8 =
      run_cli_args({"benchmark", "--loss", "5", "--jitter", "20", "--duration", "1", "--rate",
                    "200", "--seed", "8", "--json-out", seed8_json},
                   20000);
  EXPECT_EQ(seed8.exit_code, 0) << describe({}, seed8);
  const ProcessResult incompatible =
      run_cli_args({"report", "--input", raw_json, "--compare", seed8_json});
  EXPECT_EQ(incompatible.exit_code, 1) << describe({}, incompatible);
  EXPECT_TRUE(incompatible.out.empty()) << incompatible.out;
  EXPECT_FALSE(incompatible.err.empty());

  // JSON compare must not emit compatible:false content; stdout stays empty on incompatibility.
  const ProcessResult incompatible_json = run_cli_args(
      {"report", "--input", raw_json, "--compare", seed8_json, "--format", "json"});
  EXPECT_EQ(incompatible_json.exit_code, 1) << describe({}, incompatible_json);
  EXPECT_TRUE(incompatible_json.out.empty()) << incompatible_json.out;
  EXPECT_FALSE(incompatible_json.err.empty());
}

// never-seen-red
TEST(Cli, ExitCodes) {
  TempDir dir;
  ASSERT_FALSE(dir.path().empty());

  const std::string ok_json = dir.file("ok.json");
  const ProcessResult benchmark =
      run_cli_args({"benchmark", "--duration", "1", "--rate", "50", "--seed", "1", "--json-out",
                    ok_json},
                   15000);
  EXPECT_FALSE(benchmark.timed_out) << describe({}, benchmark);
  EXPECT_EQ(benchmark.exit_code, 0) << describe({}, benchmark);
  ASSERT_TRUE(path_exists(ok_json));
  const std::string ok_text = read_file(ok_json);
  EXPECT_NE(ok_text.find("\"completed\""), std::string::npos);

  const ProcessResult report_ok = run_cli_args({"report", "--input", ok_json});
  EXPECT_EQ(report_ok.exit_code, 0) << describe({}, report_ok);
  EXPECT_FALSE(report_ok.out.empty());

  const ProcessResult usage = run_cli_args({"benchmark", "--bogus", "1"});
  EXPECT_EQ(usage.exit_code, 1) << describe({}, usage);
  EXPECT_FALSE(usage.err.empty());
  EXPECT_TRUE(usage.out.empty()) << usage.out;

  const ProcessResult unreadable =
      run_cli_args({"report", "--input", dir.file("does-not-exist.json")});
  EXPECT_EQ(unreadable.exit_code, 2) << describe({}, unreadable);
  EXPECT_FALSE(unreadable.err.empty());
  EXPECT_TRUE(unreadable.out.empty()) << unreadable.out;

  ASSERT_TRUE(write_file(dir.file("not-json.json"), "this is not a report"));
  const ProcessResult invalid_json =
      run_cli_args({"report", "--input", dir.file("not-json.json")});
  EXPECT_EQ(invalid_json.exit_code, 3) << describe({}, invalid_json);
  EXPECT_FALSE(invalid_json.err.empty());
  EXPECT_TRUE(invalid_json.out.empty()) << invalid_json.out;

  for (const char* format : {"json", "csv"}) {
    const ProcessResult invalid_format = run_cli_args(
        {"report", "--input", dir.file("not-json.json"), "--format", format});
    EXPECT_EQ(invalid_format.exit_code, 3) << describe({}, invalid_format);
    EXPECT_FALSE(invalid_format.err.empty());
    EXPECT_TRUE(invalid_format.out.empty()) << invalid_format.out;
  }

  ASSERT_TRUE(write_file(dir.file("empty-object.json"), "{}"));
  const ProcessResult invalid_schema =
      run_cli_args({"report", "--input", dir.file("empty-object.json")});
  EXPECT_EQ(invalid_schema.exit_code, 3) << describe({}, invalid_schema);
  EXPECT_FALSE(invalid_schema.err.empty());
  EXPECT_TRUE(invalid_schema.out.empty()) << invalid_schema.out;

  // Compare read precedence: an unreadable file (I/O, exit 2) wins over an invalid report
  // (schema/integrity, exit 3), regardless of which path is unreadable.
  const ProcessResult compare_baseline_io = run_cli_args(
      {"report", "--input", dir.file("empty-object.json"), "--compare",
       dir.file("missing-baseline.json")});
  EXPECT_EQ(compare_baseline_io.exit_code, 2) << describe({}, compare_baseline_io);
  EXPECT_FALSE(compare_baseline_io.err.empty());
  EXPECT_TRUE(compare_baseline_io.out.empty()) << compare_baseline_io.out;
  EXPECT_NE(compare_baseline_io.err.find("missing-baseline.json"), std::string::npos)
      << compare_baseline_io.err;

  const ProcessResult compare_candidate_io = run_cli_args(
      {"report", "--input", dir.file("missing-candidate.json"), "--compare",
       dir.file("empty-object.json")});
  EXPECT_EQ(compare_candidate_io.exit_code, 2) << describe({}, compare_candidate_io);
  EXPECT_FALSE(compare_candidate_io.err.empty());
  EXPECT_TRUE(compare_candidate_io.out.empty()) << compare_candidate_io.out;
  EXPECT_NE(compare_candidate_io.err.find("missing-candidate.json"), std::string::npos)
      << compare_candidate_io.err;

  const ProcessResult compare_both_invalid = run_cli_args(
      {"report", "--input", dir.file("empty-object.json"), "--compare",
       dir.file("not-json.json")});
  EXPECT_EQ(compare_both_invalid.exit_code, 3) << describe({}, compare_both_invalid);
  EXPECT_FALSE(compare_both_invalid.err.empty());
  EXPECT_TRUE(compare_both_invalid.out.empty()) << compare_both_invalid.out;

  std::string incomplete_text = ok_text;
  ASSERT_TRUE(replace_json_string_value(&incomplete_text, "status", "incomplete"));
  ASSERT_TRUE(write_file(dir.file("incomplete.json"), incomplete_text));
  const ProcessResult incomplete =
      run_cli_args({"report", "--input", dir.file("incomplete.json")});
  EXPECT_EQ(incomplete.exit_code, 3) << describe({}, incomplete);
  EXPECT_FALSE(incomplete.err.empty());
  // Table format renders the warning block for a schema-valid incomplete report.
  EXPECT_FALSE(incomplete.out.empty()) << describe({}, incomplete);
  EXPECT_NE(incomplete.out.find("WARNING"), std::string::npos) << incomplete.out;

  for (const char* format : {"json", "csv"}) {
    const ProcessResult incomplete_fmt = run_cli_args(
        {"report", "--input", dir.file("incomplete.json"), "--format", format});
    EXPECT_EQ(incomplete_fmt.exit_code, 3) << describe({}, incomplete_fmt);
    EXPECT_FALSE(incomplete_fmt.err.empty());
    EXPECT_TRUE(incomplete_fmt.out.empty()) << incomplete_fmt.out;
  }

  const ProcessResult compare_incomplete = run_cli_args(
      {"report", "--input", dir.file("incomplete.json"), "--compare", ok_json});
  EXPECT_EQ(compare_incomplete.exit_code, 3) << describe({}, compare_incomplete);
  EXPECT_FALSE(compare_incomplete.err.empty());
  // Table compare on an incomplete input renders a warning block rather than a comparison.
  EXPECT_FALSE(compare_incomplete.out.empty()) << describe({}, compare_incomplete);
  EXPECT_NE(compare_incomplete.out.find("WARNING"), std::string::npos)
      << compare_incomplete.out;

  const ProcessResult compare_incomplete_json = run_cli_args(
      {"report", "--input", dir.file("incomplete.json"), "--compare", ok_json, "--format",
       "json"});
  EXPECT_EQ(compare_incomplete_json.exit_code, 3) << describe({}, compare_incomplete_json);
  EXPECT_FALSE(compare_incomplete_json.err.empty());
  EXPECT_TRUE(compare_incomplete_json.out.empty()) << compare_incomplete_json.out;

  const ProcessResult write_failure = run_cli_args(
      {"benchmark", "--duration", "1", "--rate", "20", "--json-out",
       dir.file("missing-dir/out.json")},
      15000);
  EXPECT_FALSE(write_failure.timed_out) << describe({}, write_failure);
  EXPECT_EQ(write_failure.exit_code, 2) << describe({}, write_failure);
  EXPECT_FALSE(write_failure.err.empty());
}

// never-seen-red
TEST(Cli, CompareCsvRejected) {
  const ProcessResult csv_compare = run_cli_args(
      {"report", "--input", "/tmp/opencode/cli-missing-a.json", "--compare",
       "/tmp/opencode/cli-missing-b.json", "--format", "csv"},
      5000);
  EXPECT_EQ(csv_compare.exit_code, 1) << describe({}, csv_compare);
  EXPECT_FALSE(csv_compare.err.empty());
  EXPECT_TRUE(csv_compare.out.empty()) << csv_compare.out;

  const ProcessResult csv_compare_reordered = run_cli_args(
      {"report", "--format", "csv", "--input", "/tmp/opencode/cli-missing-a.json", "--compare",
       "/tmp/opencode/cli-missing-b.json"},
      5000);
  EXPECT_EQ(csv_compare_reordered.exit_code, 1) << describe({}, csv_compare_reordered);
  EXPECT_FALSE(csv_compare_reordered.err.empty());
  EXPECT_TRUE(csv_compare_reordered.out.empty()) << csv_compare_reordered.out;

  TempDir dir;
  ASSERT_FALSE(dir.path().empty());
  const std::string a_json = dir.file("a.json");
  const std::string b_json = dir.file("b.json");
  const ProcessResult run_a = run_cli_args(
      {"benchmark", "--duration", "1", "--rate", "20", "--seed", "1", "--json-out", a_json},
      15000);
  const ProcessResult run_b = run_cli_args(
      {"benchmark", "--duration", "1", "--rate", "20", "--seed", "2", "--json-out", b_json},
      15000);
  ASSERT_EQ(run_a.exit_code, 0) << describe({}, run_a);
  ASSERT_EQ(run_b.exit_code, 0) << describe({}, run_b);

  const ProcessResult table =
      run_cli_args({"report", "--input", a_json, "--compare", b_json}, 5000);
  EXPECT_EQ(table.exit_code, 1) << describe({}, table);
  EXPECT_TRUE(table.out.empty()) << table.out;
  EXPECT_FALSE(table.err.empty());

  const ProcessResult json = run_cli_args(
      {"report", "--input", a_json, "--compare", b_json, "--format", "json"}, 5000);
  EXPECT_EQ(json.exit_code, 1) << describe({}, json);
  EXPECT_TRUE(json.out.empty()) << json.out;
  EXPECT_FALSE(json.err.empty());
}

TEST(Cli, SenderReorderRequiresDuration) {
  // --reorder > 0 needs a finite offer window; reject at the CLI boundary (exit 1), not at runtime.
  const ProcessResult reorder_no_duration = run_cli_args(
      {"sender", "--port", "45553", "--rate", "10", "--reorder", "1"}, 5000);
  EXPECT_FALSE(reorder_no_duration.timed_out) << describe({}, reorder_no_duration);
  EXPECT_EQ(reorder_no_duration.exit_code, 1) << describe({}, reorder_no_duration);
  EXPECT_TRUE(reorder_no_duration.out.empty()) << reorder_no_duration.out;
  EXPECT_FALSE(reorder_no_duration.err.empty());
  EXPECT_NE(reorder_no_duration.err.find("--reorder"), std::string::npos)
      << reorder_no_duration.err;

  // --reorder 0 without --duration remains valid and runs until signalled.
  {
    UdpPortHolder holder;
    ASSERT_NE(holder.port(), 0);
    Child sender = Child::spawn({"sender", "--host", "127.0.0.1", "--port",
                                 std::to_string(holder.port()), "--rate", "50", "--reorder",
                                 "0"});
    ASSERT_TRUE(sender.valid());
    std::this_thread::sleep_for(std::chrono::milliseconds(250));
    EXPECT_TRUE(sender.send_signal(SIGINT));
    const ProcessResult result = sender.wait_for(5000);
    EXPECT_FALSE(result.timed_out) << describe({}, result);
    EXPECT_EQ(result.exit_code, 130)
        << "term_signal=" << result.term_signal << " stderr=" << result.err;
  }
}

// never-seen-red
TEST(Cli, SignalCleanStop) {
  {
    UdpPortHolder holder;
    ASSERT_NE(holder.port(), 0);
    Child sender =
        Child::spawn({"sender", "--host", "127.0.0.1", "--port", std::to_string(holder.port()),
                      "--rate", "50"});
    ASSERT_TRUE(sender.valid());
    std::this_thread::sleep_for(std::chrono::milliseconds(250));
    EXPECT_TRUE(sender.send_signal(SIGINT));
    const ProcessResult result = sender.wait_for(5000);
    EXPECT_FALSE(result.timed_out);
    EXPECT_EQ(result.exit_code, 130)
        << "term_signal=" << result.term_signal << " stderr=" << result.err;
    EXPECT_FALSE(result.out.empty());
    expect_ascii_within_width(result.out, "sender signal summary");
  }
  {
    const std::uint16_t port = free_udp_port();
    ASSERT_NE(port, 0);
    Child receiver = Child::spawn({"receiver", "--port", std::to_string(port)});
    ASSERT_TRUE(receiver.valid());
    std::this_thread::sleep_for(std::chrono::milliseconds(250));
    EXPECT_TRUE(receiver.send_signal(SIGINT));
    const ProcessResult result = receiver.wait_for(5000);
    EXPECT_FALSE(result.timed_out) << describe({}, result);
    EXPECT_EQ(result.exit_code, 130)
        << "term_signal=" << result.term_signal << " stderr=" << result.err;
    EXPECT_FALSE(result.out.empty());
    EXPECT_NE(result.out.find("stop_reason: signal SIGINT"), std::string::npos)
        << result.out;
    EXPECT_NE(result.out.find("configured_duration_s: n/a"), std::string::npos)
        << result.out;
    expect_ascii_within_width(result.out, "receiver signal summary");
  }
  {
    TempDir dir;
    ASSERT_FALSE(dir.path().empty());
    const std::string aborted_json = dir.file("aborted.json");
    const std::string aborted_csv = dir.file("aborted.csv");
    Child bench = Child::spawn({"benchmark", "--duration", "30", "--rate", "1000", "--json-out",
                                aborted_json, "--csv-out", aborted_csv});
    ASSERT_TRUE(bench.valid());
    std::this_thread::sleep_for(std::chrono::milliseconds(300));
    EXPECT_TRUE(bench.send_signal(SIGTERM));
    const ProcessResult result = bench.wait_for(8000);
    EXPECT_FALSE(result.timed_out);
    EXPECT_EQ(result.exit_code, 143)
        << "term_signal=" << result.term_signal << " stderr=" << result.err;
    ASSERT_TRUE(path_exists(aborted_json));
    const std::string text = read_file(aborted_json);
    std::string status;
    ASSERT_TRUE(json_string_value(text, "status", &status)) << text;
    EXPECT_EQ(status, "aborted") << text;
    EXPECT_FALSE(path_exists(aborted_csv));
    EXPECT_FALSE(result.out.empty());
  }
  {
    // Signal exit code wins over output-write failure after orderly abort.
    TempDir dir;
    ASSERT_FALSE(dir.path().empty());
    const std::string unwritable_json = dir.file("missing/sub/out.json");
    Child bench = Child::spawn({"benchmark", "--duration", "30", "--rate", "1000", "--json-out",
                                unwritable_json});
    ASSERT_TRUE(bench.valid());
    std::this_thread::sleep_for(std::chrono::milliseconds(300));
    EXPECT_TRUE(bench.send_signal(SIGTERM));
    const ProcessResult result = bench.wait_for(8000);
    EXPECT_FALSE(result.timed_out);
    EXPECT_EQ(result.exit_code, 143)
        << "term_signal=" << result.term_signal << " stderr=" << result.err;
    EXPECT_FALSE(path_exists(unwritable_json));
    EXPECT_FALSE(result.err.empty());
    EXPECT_FALSE(result.out.empty());
    expect_ascii_within_width(result.out, "aborted benchmark table");
  }
}

// never-seen-red
TEST(Cli, BenchmarkDefaultJsonOut) {
  TempDir dir;
  ASSERT_FALSE(dir.path().empty());
  const ProcessResult result = run_cli_args(
      {"benchmark", "--duration", "1", "--rate", "20", "--seed", "1"}, 15000, dir.path());
  EXPECT_FALSE(result.timed_out) << describe({}, result);
  EXPECT_EQ(result.exit_code, 0) << describe({}, result);
  EXPECT_TRUE(result.err.empty()) << result.err;
  const std::string default_json = dir.file("results.json");
  ASSERT_TRUE(path_exists(default_json));
  const std::string text = read_file(default_json);
  std::string status;
  ASSERT_TRUE(json_string_value(text, "status", &status)) << text;
  EXPECT_EQ(status, "completed") << text;
  const ProcessResult report =
      run_cli_args({"report", "--input", default_json, "--format", "json"});
  EXPECT_EQ(report.exit_code, 0) << describe({}, report);

  // The default --json-out is CWD-relative, so a relative --csv-out collision is a usage error.
  TempDir collision_dir;
  ASSERT_FALSE(collision_dir.path().empty());
  const ProcessResult collision = run_cli_args(
      {"benchmark", "--duration", "1", "--rate", "20", "--csv-out", "results.json"}, 5000,
      collision_dir.path());
  EXPECT_EQ(collision.exit_code, 1) << describe({}, collision);
  EXPECT_FALSE(collision.err.empty());
  EXPECT_TRUE(collision.out.empty()) << collision.out;
  EXPECT_FALSE(path_exists(collision_dir.file("results.json")));
}
