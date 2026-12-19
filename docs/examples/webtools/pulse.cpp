// pulse: a city dashboard in the terminal. For every city it geocodes the name,
// fetches the weather forecast and the exchange rate of the local currency, and
// prints everything as a tree. Cities are looked up concurrently; a city that
// fails shows up as an error node and does not affect the others.
//
//   pulse [city ...]            (default: Berlin Tokyo "New York" Reykjavik Cairo Oslo Atlantis)
//
// The data comes from a mock weather/currency service started in the same
// process (the HTTP client here speaks plain HTTP on loopback only, no TLS), but
// the client code is what you would write against a real API.
#include "http.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>

using namespace std::chrono_literals;
using anyhow::ensure;
using anyhow::Result;
using aio::Task;
using http::Request;
using http::Response;

// ---- the mock service ---------------------------------------------------------

struct CityData { const char *key, *name, *country, *currency; double lat, lon, usd_rate; };
static const CityData kCities[] = {
    {"berlin", "Berlin", "DE", "EUR", 52.5, 13.4, 0.92},
    {"tokyo", "Tokyo", "JP", "JPY", 35.7, 139.7, 151.3},
    {"new york", "New York", "US", "USD", 40.7, -74.0, 1.0},
    {"reykjavik", "Reykjavik", "IS", "ISK", 64.1, -21.9, 138.2},
    {"cairo", "Cairo", "EG", "EGP", 30.0, 31.2, 0},    // no rate published
    {"oslo", "Oslo", "NO", "NOK", 59.9, 10.7, 10.6},   // forecast service is down for Oslo
};
static const char *kConditions[] = {"clear", "partly cloudy", "cloudy", "light rain", "rain", "snow"};
static const char *kDays[] = {"Mon", "Tue", "Wed", "Thu", "Fri"};

static std::string lower(std::string s) { for (char &c : s) c = char(std::tolower((unsigned char)c)); return s; }
static std::string decode(std::string s) {   // '+' and %20 as a space
  std::string o;
  for (size_t i = 0; i < s.size(); ++i)
    o += s[i] == '+' ? ' ' : s[i] == '%' && s.substr(i, 3) == "%20" ? (i += 2, ' ') : s[i];
  return o;
}

Task<Response> weather_service(Request r) {
  co_await aio::sleep_for(25ms);
  auto path = r.path();
  if (path == "/geo") {
    auto key = lower(decode(r.query("city")));
    for (auto &c : kCities)
      if (key == c.key)
        co_return Response{200, std::format(R"({{"name":"{}","country":"{}","currency":"{}","lat":{},"lon":{}}})",
                                            c.name, c.country, c.currency, c.lat, c.lon)};
    co_return Response{404, "no such city"};
  }
  if (path == "/forecast") {
    double lat = std::atof(r.query("lat").c_str()), lon = std::atof(r.query("lon").c_str());
    if (std::abs(lat - 59.9) < 0.01) co_return Response{503, "forecast backend is down"};
    co_await aio::sleep_for(60ms);
    json::Array days;
    double base = 25 - std::abs(lat) * 0.45;   // colder away from the equator
    for (int d = 0; d < 5; ++d) {
      double hi = std::round(base + 3 * std::sin(lon / 20 + d)), lo = hi - 4 - d % 3;
      days.push_back(json::Object{{"day", kDays[d]}, {"high", hi}, {"low", lo},
                                  {"sky", kConditions[(int(std::abs(lat + lon)) + d * 2) % 6]}});
    }
    co_return Response{200, json::Value(json::Object{{"now", std::round(base)}, {"sky", kConditions[int(std::abs(lat)) % 6]},
                                                     {"days", std::move(days)}}).dump()};
  }
  if (path == "/rates") {
    for (auto &c : kCities)
      if (r.query("to") == c.currency && c.usd_rate > 0)
        co_return Response{200, std::format(R"({{"base":"USD","to":"{}","rate":{}}})", c.currency, c.usd_rate)};
    co_return Response{404, "no rate for " + r.query("to")};
  }
  co_return Response{404, "no such endpoint"};
}

// ---- the client: each step returns the next, richer object ----------------------

struct Day { std::string day, sky; int high, low; };
struct Report {
  std::string city, country, currency, sky;
  int now;
  std::vector<Day> days;
  double rate;   // USD -> local currency
};

struct Forecast {
  uint16_t port; std::string city, country, currency, sky; int now; std::vector<Day> days;
  Task<Result<Report>> with_rate(this Forecast self) {
    json::Value v = http::get_json(self.port, "/rates?to=" + self.currency).co_await??;
    co_return Report{self.city, self.country, self.currency, self.sky, self.now, self.days, v.find("rate")??.as_number()??};
  }
};
struct Place {
  uint16_t port; std::string city, country, currency; double lat, lon;
  Task<Result<Forecast>> with_forecast(this Place self) {
    json::Value v = http::get_json(self.port, std::format("/forecast?lat={}&lon={}", self.lat, self.lon)).co_await??;
    std::vector<Day> days;
    for (size_t i = 0;; ++i) {
      auto d = v.find("days")??.at(i);
      if (!d.p) break;
      days.push_back({d.p->find("day")??.as_string()??, d.p->find("sky")??.as_string()??,
                      int(d.p->find("high")??.as_number()??), int(d.p->find("low")??.as_number()??)});
    }
    ensure(!days.empty(), "the forecast for {} has no days", self.city)??;
    co_return Forecast{self.port, self.city, self.country, self.currency, v.find("sky")??.as_string()??,
                       int(v.find("now")??.as_number()??), std::move(days)};
  }
};
struct Service {
  uint16_t port;
  Task<Result<Place>> geocode(this Service self, std::string city) {
    std::string q;
    for (char c : city) q += c == ' ' ? std::string("%20") : std::string(1, c);
    json::Value v = http::get_json(self.port, "/geo?city=" + q).co_await??;
    co_return Place{self.port, v.find("name")??.as_string()??, v.find("country")??.as_string()??,
                    v.find("currency")??.as_string()??, v.find("lat")??.as_number()??, v.find("lon")??.as_number()??};
  }
};

// clang-format off
Task<Result<Report>> city_report(Service api, std::string name) {
  Report report = api
      .geocode(name)
      .context("looking the city up")
      .co_await??
      .with_forecast()
      .context("fetching the forecast")
      .co_await??
      .with_rate()
      .context("fetching the exchange rate")
      .co_await??;
  co_return report;
}
// clang-format on

// ---- the tree -----------------------------------------------------------------

struct Tree {
  std::string label;
  std::vector<Tree> kids;
  void print(const std::string &prefix = "", bool root = true, bool last = true) const {
    std::printf("%s%s%s\n", prefix.c_str(), root ? "" : (last ? "└─ " : "├─ "), label.c_str());
    std::string next = prefix + (root ? "" : (last ? "   " : "│  "));
    for (size_t i = 0; i < kids.size(); ++i)
      kids[i].print(next, false, i + 1 == kids.size());
  }
};

Tree to_tree(const std::string &asked, const Result<Report> &r) {
  if (!r) {
    // The error chain, outermost first, becomes a little subtree.
    Tree t{"✗ " + asked, {}};
    Tree *at = &t;
    for (auto &m : r.error().chain()) {
      at->kids.push_back({m, {}});
      at = &at->kids.back();
    }
    return t;
  }
  auto &c = r.value();
  Tree t{std::format("{} ({})", c.city, c.country), {}};
  t.kids.push_back({std::format("now: {}°C, {}", c.now, c.sky), {}});
  Tree fc{"forecast", {}};
  for (auto &d : c.days)
    fc.kids.push_back({std::format("{}  {:>3}° / {:>3}°  {}", d.day, d.high, d.low, d.sky), {}});
  t.kids.push_back(std::move(fc));
  t.kids.push_back({std::format("100 USD = {:.1f} {}", 100 * c.rate, c.currency), {}});
  return t;
}

Task<Result<int>> run(uint16_t port, std::vector<std::string> cities) {
  Service api{port};
  std::vector<Task<Result<Report>>> jobs;
  for (auto &c : cities)
    jobs.push_back(city_report(api, c));
  auto t0 = aio::Clock::now();
  auto results = co_await aio::when_all(std::move(jobs));
  auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(aio::Clock::now() - t0).count();

  Tree root{std::format("pulse: {} cities in {} ms", cities.size(), ms), {}};
  int failed = 0;
  for (size_t i = 0; i < cities.size(); ++i) {
    failed += !results[i];
    root.kids.push_back(to_tree(cities[i], results[i]));
  }
  root.print();
  co_return failed;
}

int main(int argc, char **argv) {
  std::vector<std::string> cities(argv + 1, argv + argc);
  if (cities.empty()) cities = {"Berlin", "Tokyo", "New York", "Reykjavik", "Cairo", "Oslo", "Atlantis"};
  auto l = aio::Listener::bind_any();
  if (!l) return std::fprintf(stderr, "%s\n", l.error().message().c_str()), 2;
  aio::spawn(http::serve(*l, weather_service));
  auto r = aio::block_on(run(l->port(), cities));
  if (!r) return std::fprintf(stderr, "%s\n", r.error().message().c_str()), 2;
  return *r ? 1 : 0;
}
