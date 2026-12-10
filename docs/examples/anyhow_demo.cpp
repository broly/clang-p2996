// Demo and self-check of anyhow.hpp. Build and run with a compiler from this fork:
//   clang++ -std=c++23 -ferror-propagation anyhow_demo.cpp -o anyhow_demo && ./anyhow_demo
#include "anyhow.hpp"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <map>
#include <system_error>
#include <stdexcept>

using anyhow::bail;
using anyhow::context;
using anyhow::ensure;
using anyhow::Result;
using anyhow::with_context;

// ---- a fake file system and config parser, with their own error types -------

struct IoError {
  std::string path;
  int code;
  std::string what() const { return std::format("No such file or directory (os error {})", code); }
};
struct ParseError {
  int line;
  std::string detail;
  std::string what() const { return std::format("line {}: {}", line, detail); }
};
struct Config { std::string host; int port; };

std::expected<std::string, IoError> read_file(const std::string &path) {
  static const std::map<std::string, std::string> fs = {
      {"good.conf", "host=localhost\nport=8080"},
      {"bad.conf", "host=a\nport=oops"},
      {"range.conf", "host=a\nport=70000"},
      {"nohost.conf", "host=\nport=80"},
  };
  if (auto it = fs.find(path); it != fs.end())
    return it->second;
  return std::unexpected(IoError{path, 2});
}

std::expected<Config, ParseError> parse_config(const std::string &text) {
  Config cfg{};
  int line = 0;
  size_t pos = 0;
  while (pos <= text.size()) {
    size_t end = text.find('\n', pos);
    std::string l = text.substr(pos, end == std::string::npos ? end : end - pos);
    ++line;
    auto eq = l.find('=');
    if (eq == std::string::npos)
      return std::unexpected(ParseError{line, "expected key=value"});
    std::string key = l.substr(0, eq), val = l.substr(eq + 1);
    if (key == "host") cfg.host = val;
    else if (key == "port") {
      if (val.empty() || !std::ranges::all_of(val, ::isdigit))
        return std::unexpected(ParseError{line, std::format("invalid port '{}'", val)});
      cfg.port = std::stoi(val);
    }
    if (end == std::string::npos) break;
    pos = end + 1;
  }
  return cfg;
}

// ---- the application, written the way one writes it with anyhow --------------

int lazy_calls = 0;  // counts evaluations of the with_context closure

Result<Config> load_config(const std::string &path) {
  auto text = (read_file(path) | with_context([&] { ++lazy_calls; return std::format("failed to read {}", path); }))??;
  auto cfg = (parse_config(text) | context("invalid configuration"))??;
  ensure(cfg.port > 0 && cfg.port < 65536, "port {} is out of range", cfg.port)??;
  return cfg;
}

Result<std::string> endpoint(const std::string &path) {
  auto cfg = (load_config(path) | context("building endpoint"))??;
  if (cfg.host.empty())
    return bail("host must not be empty in {}", path);
  return std::format("{}:{}", cfg.host, cfg.port);
}

Result<std::vector<std::string>> endpoints(const std::vector<std::string> &paths) {
  std::vector<std::string> out;
  for (auto &p : paths)
    out.push_back(endpoint(p)??);   // the first failure leaves the loop and the function
  return out;
}

Result<int> first_digit(std::string_view s) {
  auto it = std::ranges::find_if(s, ::isdigit);
  std::optional<int> d;
  if (it != s.end()) d = *it - '0';
  return (d | context("no digit in input"))??;   // Option::context
}

Result<void> check_all_positive(const std::vector<int> &v) {
  for (int x : v)
    ensure(x > 0, "expected a positive number, got {}", x)??;   // Result<void> as a statement
  return {};
}

// ---- tiny test harness -------------------------------------------------------

int checks = 0, failed = 0;
#define CHECK(cond)                                                            \
  do {                                                                         \
    ++checks;                                                                  \
    if (!(cond)) { ++failed; std::printf("  CHECK FAILED line %d: %s\n", __LINE__, #cond); } \
  } while (0)

void show(const char *title, const anyhow::Error &e) {
  std::printf("\n--- %s\n{}   -> %s\n{:#}  -> %s\n{:?}  ->\n%s\n", title,
              std::format("{}", e).c_str(), std::format("{:#}", e).c_str(),
              std::format("{:?}", e).c_str());
}

int main() {
  std::puts("=== anyhow-style errors on top of '??' ===");

  {  // success: nothing is formatted, with_context's closure never runs
    auto r = endpoint("good.conf");
    std::printf("\ngood.conf -> %s\n", r ? r->c_str() : "ERROR");
    CHECK(r && *r == "localhost:8080");
    CHECK(lazy_calls == 0);
  }
  {  // io error, three layers of context, downcast to the original type
    auto r = endpoint("missing.conf");
    CHECK(!r);
    show("missing.conf (IoError + two context layers)", r.error());
    auto c = r.error().chain();
    CHECK(c.size() == 3);
    CHECK(c[0] == "building endpoint");
    CHECK(c[1] == "failed to read missing.conf");
    CHECK(r.error().root_cause() == "No such file or directory (os error 2)");
    CHECK(r.error().is<IoError>());
    CHECK(r.error().downcast_ref<IoError>()->path == "missing.conf");
    CHECK(!r.error().is<ParseError>());
    CHECK(lazy_calls == 1);  // evaluated once, on failure only
  }
  {  // parse error carries structured data
    auto r = endpoint("bad.conf");
    CHECK(!r);
    show("bad.conf (ParseError)", r.error());
    CHECK(r.error().downcast_ref<ParseError>() && r.error().downcast_ref<ParseError>()->line == 2);
    CHECK(r.error().chain().size() == 3);
    CHECK(r.error().alternate() == "building endpoint: invalid configuration: line 2: invalid port 'oops'");
  }
  {  // ensure!
    auto r = endpoint("range.conf");
    CHECK(!r);
    show("range.conf (ensure)", r.error());
    CHECK(r.error().root_cause() == "port 70000 is out of range");
    CHECK(!r.error().is<IoError>());
  }
  {  // bail!
    auto r = endpoint("nohost.conf");
    CHECK(!r);
    show("nohost.conf (bail)", r.error());
    CHECK(r.error().message() == "host must not be empty in nohost.conf");
    CHECK(r.error().chain().size() == 1);
  }
  {  // '??' in a loop: stops at the first failing element
    auto ok = endpoints({"good.conf", "good.conf"});
    CHECK(ok && ok->size() == 2);
    int before = lazy_calls;
    auto r = endpoints({"good.conf", "missing.conf", "bad.conf"});
    CHECK(!r);
    CHECK(lazy_calls == before + 1);  // bad.conf was never reached
    std::printf("\nloop stopped at: %s\n", std::format("{:#}", r.error()).c_str());
  }
  {  // Option::context
    auto good = first_digit("a7");
    auto bad = first_digit("abc");
    CHECK(good && *good == 7);
    CHECK(!bad && bad.error().message() == "no digit in input");
    show("first_digit(\"abc\") (Option::context)", bad.error());
  }
  {  // Result<void> with ensure
    CHECK(check_all_positive({1, 2, 3}).has_value());
    auto r = check_all_positive({1, -2, 3});
    CHECK(!r && r.error().message() == "expected a positive number, got -2");
  }
  {  // anything converts into anyhow::Error: that is `impl From<E>`
    auto from_string = []() -> Result<int> { std::expected<int, std::string> e = std::unexpected(std::string("plain string")); return e??; };
    auto from_ec = []() -> Result<int> { std::expected<int, std::error_code> e = std::unexpected(std::make_error_code(std::errc::permission_denied)); return e??; };
    auto from_exc = []() -> Result<int> { std::expected<int, std::runtime_error> e = std::unexpected(std::runtime_error("boom")); return e??; };
    CHECK(from_string().error().message() == "plain string");
    CHECK(from_ec().error().message() == "Permission denied");
    CHECK(from_exc().error().message() == "boom");
    CHECK(from_exc().error().is<std::runtime_error>());
    std::printf("\nstd::string / std::error_code / std::runtime_error -> '%s' / '%s' / '%s'\n",
                from_string().error().message().c_str(), from_ec().error().message().c_str(),
                from_exc().error().message().c_str());
  }
  {  // anyhow!(...) and Error::msg
    auto e = anyhow::format_err("code {} from {}", 7, "backend");
    CHECK(e.message() == "code 7 from backend");
    CHECK(anyhow::Error::msg("plain").message() == "plain");
  }

  std::printf("\n%d checks, %d failed\n", checks, failed);
  return failed ? 1 : 0;
}
