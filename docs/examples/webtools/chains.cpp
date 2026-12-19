// Rust-style vertical chains: every step returns the next object, and each
// line is `.step().co_await??`.
//
//   Repo ci = api
//       .login("ada", "secret").co_await??
//       .profile().co_await??
//       ...
//
// Three scenarios against an in-process "forge" server:
//   1. a deep async chain (login -> profile -> org -> repo -> CI report),
//   2. a mixed chain: async steps and plain `Result` steps in one expression
//      (find release -> download -> verify -> install),
//   3. concurrent chains: every repository's CI, each a chain of its own.
//
// Note on formatting: clang-format does not know `.co_await??`; it will reflow
// these chains. Keep them under `// clang-format off` / `on`.
#include "http.hpp"

#include <algorithm>
#include <cstdio>

using namespace std::chrono_literals;
using anyhow::bail;
using anyhow::ensure;
using anyhow::Result;
using aio::Task;
using http::Request;
using http::Response;

// ---- the server ---------------------------------------------------------------

static uint64_t fnv1a(std::string_view s) {
  uint64_t h = 1469598103934665603ull;
  for (unsigned char c : s) { h ^= c; h *= 1099511628211ull; }
  return h;
}
static std::string artifact_bytes(const std::string &name) { return "binary:" + name + std::string(2048, 'x'); }

Task<Response> forge(Request r) {
  auto path = r.path();
  auto token = r.query("token");
  auto user_of = [&]() -> std::string { return token.rfind("t-", 0) == 0 ? token.substr(2) : ""; };
  co_await aio::sleep_for(15ms);

  if (path == "/login") {
    if (r.query("pw") == "secret" && (r.query("u") == "ada" || r.query("u") == "bob"))
      co_return Response{200, std::format(R"({{"token":"t-{}"}})", r.query("u"))};
    co_return Response{401, "bad credentials"};
  }
  if (path.rfind("/release/", 0) == 0) {
    auto repo = path.substr(9);
    auto bytes = artifact_bytes(repo);
    uint64_t sum = fnv1a(bytes) ^ (repo == "docs" ? 1 : 0);   // docs has a corrupt checksum
    co_return Response{200, std::format(R"({{"version":"1.4.2","file":"{}.bin","fnv":"{:016x}"}})", repo, sum)};
  }
  if (path.rfind("/dl/", 0) == 0) {
    auto file = path.substr(4);
    co_return Response{200, artifact_bytes(file.substr(0, file.find('.')))};
  }
  if (user_of().empty()) co_return Response{401, "missing or invalid token"};
  if (path == "/me")
    co_return Response{200, std::format(R"({{"name":"{}","org":"acme"}})", user_of())};
  if (path == "/orgs/acme") {
    if (user_of() == "bob") co_return Response{403, "bob is not a member of acme"};
    co_return Response{200, R"({"name":"Acme Inc","repos":["compiler","docs","infra"]})"};
  }
  if (path.rfind("/ci/", 0) == 0) {
    auto repo = path.substr(4);
    co_await aio::sleep_for(std::chrono::milliseconds(40 + 10 * int(repo.size())));
    if (repo == "infra") co_return Response{503, "CI runners are offline"};
    co_return Response{200, std::format(R"({{"repo":"{}","status":"{}","minutes":{}}})", repo,
                                       repo == "docs" ? "failing" : "passing", repo.size() * 3)};
  }
  co_return Response{404, "no such route"};
}

// ---- a typed client: each step hands back the next object ---------------------
// (`this X self` copies the object into the coroutine frame, so a chain over
// temporaries is safe.)

struct CiReport { std::string repo, status; int minutes; };
struct Repo {
  uint16_t port; std::string token, name;
  Task<Result<CiReport>> ci(this Repo self) {
    json::Value v = http::get_json(self.port, std::format("/ci/{}?token={}", self.name, self.token)).co_await??;
    co_return CiReport{self.name, v.find("status")??.as_string()??, int(v.find("minutes")??.as_number()??)};
  }
};
struct Org {
  uint16_t port; std::string token, name;
  std::vector<std::string> repos;
  Task<Result<Repo>> repo(this Org self, std::string which) {
    ensure(std::ranges::count(self.repos, which) > 0, "organization '{}' has no repository '{}'", self.name, which)??;
    co_return Repo{self.port, self.token, which};
  }
};
struct Profile {
  uint16_t port; std::string token, name, org;
  Task<Result<Org>> organization(this Profile self) {
    json::Value v = http::get_json(self.port, "/orgs/" + self.org + "?token=" + self.token).co_await??;
    std::vector<std::string> repos;
    for (size_t i = 0;; ++i) {
      auto r = v.find("repos")??.at(i);   // a Ref that owns its document, so the temporary is no problem
      if (!r.p) break;
      repos.push_back(r.p->as_string()??);
    }
    co_return Org{self.port, self.token, v.find("name")??.as_string()??, std::move(repos)};
  }
};
struct Session {
  uint16_t port; std::string token;
  Task<Result<Profile>> profile(this Session self) {
    json::Value v = http::get_json(self.port, "/me?token=" + self.token).co_await??;
    co_return Profile{self.port, self.token, v.find("name")??.as_string()??, v.find("org")??.as_string()??};
  }
};
struct Api {
  uint16_t port;
  Task<Result<Session>> login(this Api self, std::string user, std::string password) {
    json::Value v = http::get_json(self.port, std::format("/login?u={}&pw={}", user, password)).co_await??;
    co_return Session{self.port, v.find("token")??.as_string()??};
  }
};

// ---- scenario 1: a deep async chain -------------------------------------------

// clang-format off
Task<Result<CiReport>> ci_of(Api api, std::string user, std::string pw, std::string repo) {
  CiReport report = api
      .login(user, pw)
      .context("logging in")
      .co_await??
      .profile()
      .context("reading the profile")
      .co_await??
      .organization()
      .context("loading the organization")
      .co_await??
      .repo(repo)
      .co_await??
      .ci()
      .context("fetching the CI report")
      .co_await??;
  co_return report;
}
// clang-format on

// ---- scenario 2: async and plain steps in one chain ---------------------------

struct Verified {
  std::string repo; size_t size;
  Result<std::string> install(this Verified self, std::string_view prefix) {      // plain step
    ensure(self.size > 0, "empty artifact")??;
    return std::format("{}/{} ({} bytes)", prefix, self.repo, self.size);
  }
};
struct Artifact {
  std::string repo, bytes, expected_fnv;
  Result<Verified> verify(this Artifact self) {                                    // plain step
    auto got = std::format("{:016x}", fnv1a(self.bytes));
    ensure(got == self.expected_fnv, "checksum of {} does not match: {} != {}", self.repo, got, self.expected_fnv)??;
    return Verified{self.repo, self.bytes.size()};
  }
};
struct Release {
  uint16_t port; std::string repo, file, fnv;
  Task<Result<Artifact>> download(this Release self) {                             // async step
    http::Response body = http::get(self.port, "/dl/" + self.file).co_await??;
    co_return Artifact{self.repo, std::move(body.body), self.fnv};
  }
};
struct Releases {
  uint16_t port;
  Task<Result<Release>> latest(this Releases self, std::string repo) {
    json::Value v = http::get_json(self.port, "/release/" + repo).co_await??;
    co_return Release{self.port, repo, v.find("file")??.as_string()??, v.find("fnv")??.as_string()??};
  }
};

// clang-format off
Task<Result<std::string>> install_latest(Releases releases, std::string repo) {
  std::string where = releases
      .latest(repo)
      .context("looking up the release")
      .co_await??
      .download()
      .context("downloading the artifact")
      .co_await??
      .verify()??
      .install("/opt")??;
  co_return where;
}
// clang-format on

// ---- scenario 3: concurrent chains --------------------------------------------

// clang-format off
Task<Result<std::vector<CiReport>>> ci_of_all(Api api) {
  Org org = api
      .login("ada", "secret")
      .co_await??
      .profile()
      .co_await??
      .organization()
      .co_await??;

  std::vector<Task<Result<CiReport>>> reports;
  for (auto &name : org.repos)
    reports.push_back(org.repo(name).co_await?? .ci());   // one chain per repository, started together
  std::vector<CiReport> ok;
  for (auto &r : co_await aio::when_all(std::move(reports))) {
    if (r) ok.push_back(*r);
    else std::printf("    (skipped: %s)\n", std::format("{:#}", r.error()).c_str());
  }
  co_return ok;
}
// clang-format on

// ---- driver -------------------------------------------------------------------

template <class T> void show(const char *what, const Result<T> &r, auto &&render) {
  if (r) std::printf("  %-34s ok:    %s\n", what, render(*r).c_str());
  else   std::printf("  %-34s ERROR: %s\n", what, std::format("{:#}", r.error()).c_str());
}

Task<Result<void>> scenarios(uint16_t port) {
  Api api{port};
  auto ci = [](const CiReport &c) { return std::format("{} is {} ({} min)", c.repo, c.status, c.minutes); };

  std::printf("1. login -> profile -> org -> repo -> CI\n");
  show("ada / compiler",      co_await ci_of(api, "ada", "secret", "compiler"), ci);
  show("ada / docs",          co_await ci_of(api, "ada", "secret", "docs"), ci);
  show("ada / wiki (no repo)", co_await ci_of(api, "ada", "secret", "wiki"), ci);
  show("ada / infra (CI down)", co_await ci_of(api, "ada", "secret", "infra"), ci);
  show("ada, wrong password", co_await ci_of(api, "ada", "oops", "compiler"), ci);
  show("bob (not in the org)", co_await ci_of(api, "bob", "secret", "compiler"), ci);

  std::printf("\n2. release -> download -> verify -> install\n");
  auto str = [](const std::string &s) { return s; };
  show("compiler", co_await install_latest(Releases{port}, "compiler"), str);
  show("docs (corrupt checksum)", co_await install_latest(Releases{port}, "docs"), str);

  std::printf("\n3. one chain per repository, concurrently\n");
  auto t0 = aio::Clock::now();
  auto all = co_await ci_of_all(api);
  auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(aio::Clock::now() - t0).count();
  show("all repositories", all, [](const std::vector<CiReport> &v) {
    std::string s;
    for (auto &c : v) s += (s.empty() ? "" : ", ") + c.repo + "=" + c.status;
    return s;
  });
  std::printf("  (%ld ms in total)\n", long(ms));
  co_return {};
}

int main() {
  auto l = aio::Listener::bind_any();
  if (!l) return std::fprintf(stderr, "%s\n", l.error().message().c_str()), 2;
  aio::spawn(http::serve(*l, forge));
  auto r = aio::block_on(scenarios(l->port()));
  return r ? 0 : 1;
}
