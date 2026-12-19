// A configuration linter: validates JSON files (or the built-in samples) and
// reports every problem with the path that led to it. No coroutines here; this
// is plain `??` on three kinds of operand:
//   * json::Ref lookups (opted in through std::try_traits),
//   * std::optional    (built in: the failure is std::nullopt),
//   * anyhow::Result   (std::expected, the failure carries the context chain).
//
//   config_lint [file.json ...]
#include "json.hpp"

#include <charconv>
#include <cstdio>
#include <fstream>
#include <sstream>

using anyhow::bail;
using anyhow::context;
using anyhow::ensure;
using anyhow::Result;
using anyhow::with_context;
using json::Value;

// optional -> optional: "host:port" split, each step may fail.
std::optional<int> parse_port(std::string_view s) {
  int port = 0;
  auto [end, ec] = std::from_chars(s.data(), s.data() + s.size(), port);
  if (ec != std::errc() || end != s.data() + s.size()) return std::nullopt;
  return port;
}
std::optional<std::pair<std::string, int>> split_host_port(std::string_view url) {
  auto colon = url.rfind(':');
  if (colon == std::string_view::npos) return std::nullopt;
  int port = parse_port(url.substr(colon + 1))??;           // returns nullopt from here
  return std::pair{std::string(url.substr(0, colon)), port};
}

// Ref lookups: every `??` below returns an anyhow error naming the kind of thing missing.
Result<void> check_server(const Value &cfg) {
  Value server = cfg.find("server")??;
  double port = server.find("port")??.as_number()??;
  ensure(port >= 1 && port <= 65535, "port {} is out of range", port)??;
  std::string host = server.find("host")??.as_string()??;
  ensure(!host.empty(), "host must not be empty")??;
  if (auto tls = server.find("tls"); tls.p) {
    std::string cert = tls.p->find("cert")??.as_string()??;
    ensure(cert.ends_with(".pem"), "certificate '{}' is not a .pem file", cert)??;
  }
  return {};
}

Result<void> check_upstreams(const Value &cfg) {
  json::Array ups = cfg.find("upstreams")??.as_array()??;
  ensure(!ups.empty(), "at least one upstream is required")??;
  for (size_t i = 0; i < ups.size(); ++i) {
    // optional -> Result: `| context` turns the nullopt into an error with a message.
    auto check_one = [&]() -> Result<void> {
      std::string url = ups[i].find("url")??.as_string()??;
      auto hp = (split_host_port(url) | context("expected host:port"))??;
      ensure(hp.second != 0, "port 0 is not allowed")??;
      return {};
    };
    (check_one() | with_context([&] { return std::format("upstreams[{}]", i); }))??;
  }
  return {};
}

Result<void> lint(std::string_view text) {
  Value cfg = (json::parse(text) | context("not valid JSON"))??;
  (check_server(cfg) | context("in \"server\""))??;
  (check_upstreams(cfg) | context("in \"upstreams\""))??;
  return {};
}

static const std::pair<const char *, const char *> kSamples[] = {
    {"good", R"({"server":{"host":"example.org","port":8443,"tls":{"cert":"site.pem"}},
                 "upstreams":[{"url":"10.0.0.1:9000"},{"url":"10.0.0.2:9001"}]})"},
    {"no-port", R"({"server":{"host":"example.org"},"upstreams":[{"url":"a:1"}]})"},
    {"bad-cert", R"({"server":{"host":"h","port":80,"tls":{"cert":"site.crt"}},"upstreams":[{"url":"a:1"}]})"},
    {"bad-upstream", R"({"server":{"host":"h","port":80},"upstreams":[{"url":"a:1"},{"url":"nonsense"}]})"},
    {"port-typo", R"({"server":{"host":"h","port":80},"upstreams":[{"url":"a:http"}]})"},
    {"broken", R"({"server":{"host":"h",)"},
};

int main(int argc, char **argv) {
  std::vector<std::pair<std::string, std::string>> inputs;
  for (int i = 1; i < argc; ++i) {
    std::ifstream f(argv[i]);
    std::stringstream ss;
    ss << f.rdbuf();
    inputs.push_back({argv[i], f ? ss.str() : std::string()});
  }
  if (inputs.empty())
    for (auto &[n, t] : kSamples) inputs.push_back({n, t});

  int bad = 0;
  for (auto &[name, text] : inputs) {
    auto r = lint(text);
    if (r) { std::printf("%-14s ok\n", name.c_str()); continue; }
    ++bad;
    std::printf("%-14s %s\n", name.c_str(), std::format("{:#}", r.error()).c_str());
  }
  std::printf("\n%d of %zu configs have problems\n", bad, inputs.size());
  return bad ? 1 : 0;
}
