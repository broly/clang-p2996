// A parallel downloader with retries and integrity checks, against a local
// file server that is slow for big files and flaky for one of them.
//
//   fetch_tool [workers]      (default 3)
//
// The workers pull jobs from a shared queue; a job is
//   manifest entry -> GET /file/<name> -> size and checksum match -> store
// and every step is `.co_await??` or `??`. Retries are the one place where a
// failure is inspected instead of propagated.
#include "http.hpp"

#include <algorithm>
#include <cstdio>
#include <deque>

using namespace std::chrono_literals;
using anyhow::bail;
using anyhow::ensure;
using anyhow::Result;
using anyhow::with_context;
using aio::Task;
using http::Request;
using http::Response;

// ---- the server: a manifest and generated files -----------------------------

struct FileSpec { const char *name; size_t size; int latency_ms; int fail_first; };
static const FileSpec kFiles[] = {
    {"readme.txt", 1'200, 10, 0},
    {"logo.png", 48'000, 60, 0},
    {"data.bin", 900'000, 120, 0},
    {"flaky.json", 5'000, 20, 2},       // answers 503 twice, then works
    {"gone.dat", 100, 10, 1000},        // never works
    {"video.mp4", 2'500'000, 200, 0},
};
static std::map<std::string, int> g_attempts;

std::string content_of(const FileSpec &f) {
  std::string s(f.size, ' ');
  uint64_t x = std::hash<std::string>{}(f.name) | 1;
  for (char &c : s) { x ^= x << 13; x ^= x >> 7; x ^= x << 17; c = char('a' + x % 26); }
  return s;
}
uint64_t fnv1a(std::string_view s) {
  uint64_t h = 1469598103934665603ull;
  for (unsigned char c : s) { h ^= c; h *= 1099511628211ull; }
  return h;
}

Task<Response> file_server(Request r) {
  if (r.path() == "/manifest") {
    json::Array files;
    for (auto &f : kFiles)
      files.push_back(json::Object{{"name", f.name}, {"size", double(f.size)}, {"fnv", std::format("{:016x}", fnv1a(content_of(f)))}});
    co_return Response{200, json::Value(json::Object{{"files", std::move(files)}}).dump()};
  }
  auto name = r.path().substr(std::strlen("/file/"));
  for (auto &f : kFiles)
    if (name == f.name) {
      co_await aio::sleep_for(std::chrono::milliseconds(f.latency_ms));
      if (++g_attempts[name] <= f.fail_first) co_return Response{503, "try again later"};
      co_return Response{200, content_of(f)};
    }
  co_return Response{404, "no such file"};
}

// ---- the client ---------------------------------------------------------------

struct Entry { std::string name; size_t size; std::string fnv; };

Task<Result<std::vector<Entry>>> read_manifest(uint16_t port) {
  json::Value m = http::get_json(port, "/manifest").co_await??;
  std::vector<Entry> out;
  json::Value files = m.find("files")??;
  for (size_t i = 0;; ++i) {
    auto item = files.at(i);   // a Ref: the loop ends at the first missing index
    if (!item.p) break;
    Entry e;
    e.name = item.p->find("name")??.as_string()??;
    e.size = size_t(item.p->find("size")??.as_number()??);
    e.fnv = item.p->find("fnv")??.as_string()??;
    out.push_back(std::move(e));
  }
  co_return out;
}

Task<Result<size_t>> download_once(uint16_t port, const Entry &e) {
  http::Response r = http::get(port, "/file/" + e.name).co_await??;
  ensure(r.body.size() == e.size, "size mismatch: got {} bytes, expected {}", r.body.size(), e.size)??;
  ensure(std::format("{:016x}", fnv1a(r.body)) == e.fnv, "checksum mismatch: got {:016x}, manifest says {}", fnv1a(r.body), e.fnv)??;
  co_return r.body.size();
}

// Retries with exponential backoff; this is where errors are looked at.
Task<Result<size_t>> download(uint16_t port, Entry e, int attempts) {
  for (int n = 1;; ++n) {
    auto r = co_await download_once(port, e);
    if (r) co_return *r;
    auto *st = r.error().downcast_ref<http::Status>();
    bool retryable = st && st->code >= 500;
    if (!retryable || n == attempts)
      co_return std::unexpected(r.error().context(std::format("downloading {} (attempt {} of {})", e.name, n, attempts)));
    std::printf("  %-10s attempt %d failed (%s), retrying\n", e.name.c_str(), n, r.error().message().c_str());
    co_await aio::sleep_for(std::chrono::milliseconds(25 << n));
  }
}

struct Outcome { std::string name; Result<size_t> result; long ms; };

Task<Result<void>> worker(uint16_t port, std::deque<Entry> &jobs, std::vector<Outcome> &outcomes) {
  while (!jobs.empty()) {
    Entry e = std::move(jobs.front());
    jobs.pop_front();
    auto t0 = aio::Clock::now();
    auto r = co_await download(port, e, 3);
    long ms = std::chrono::duration_cast<std::chrono::milliseconds>(aio::Clock::now() - t0).count();
    outcomes.push_back({e.name, std::move(r), ms});
  }
  co_return {};
}

Task<Result<int>> run_client(uint16_t port, int workers) {
  auto manifest = (co_await read_manifest(port));
  std::deque<Entry> jobs;
  for (auto &e : (std::move(manifest) | with_context([&] { return std::string("reading the manifest"); }))??)
    jobs.push_back(e);
  std::printf("%zu files, %d workers\n", jobs.size(), workers);

  std::vector<Outcome> outcomes;
  std::vector<Task<Result<void>>> pool;
  for (int i = 0; i < workers; ++i)
    pool.push_back(worker(port, jobs, outcomes));
  auto t0 = aio::Clock::now();
  for (auto &r : co_await aio::when_all(std::move(pool)))
    std::move(r)??;
  long total_ms = std::chrono::duration_cast<std::chrono::milliseconds>(aio::Clock::now() - t0).count();

  std::ranges::sort(outcomes, {}, &Outcome::name);
  int failed = 0;
  size_t bytes = 0;
  std::printf("\n%-12s %10s %8s  %s\n", "file", "bytes", "ms", "result");
  for (auto &o : outcomes) {
    if (o.result) { bytes += *o.result; std::printf("%-12s %10zu %8ld  ok\n", o.name.c_str(), *o.result, o.ms); }
    else { ++failed; std::printf("%-12s %10s %8ld  FAILED: %s\n", o.name.c_str(), "-", o.ms, std::format("{:#}", o.result.error()).c_str()); }
  }
  std::printf("\n%zu bytes in %ld ms, %d failed\n", bytes, total_ms, failed);
  co_return failed;
}

int main(int argc, char **argv) {
  int workers = argc > 1 ? std::atoi(argv[1]) : 3;
  auto listener = aio::Listener::bind_any();
  if (!listener) return std::fprintf(stderr, "%s\n", listener.error().message().c_str()), 2;
  aio::spawn(http::serve(*listener, file_server));
  auto r = aio::block_on(run_client(listener->port(), workers));
  if (!r) { std::fprintf(stderr, "error: %s\n", std::format("{:?}", r.error()).c_str()); return 2; }
  return *r ? 1 : 0;
}
