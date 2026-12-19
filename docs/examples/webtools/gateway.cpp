// A "backend for frontend" in one process: four mock microservices and a
// gateway that aggregates them, all on one coroutine event loop.
//
//   client --> gateway /dashboard/<user> --> users      /users/<id>
//                                        --> orders     /orders?user=<id>
//                                        --> inventory  /stock/<sku>   (per order, concurrently)
//                                        --> pricing    /price/<sku>   (per order, concurrently)
//
// Every call is `service.co_await??`: await, and leave the function with the
// error if it failed. Build: ./build.sh, run: build/gateway
#include "http.hpp"

#include <cstdio>

using namespace std::chrono_literals;
using anyhow::bail;
using anyhow::context;
using anyhow::Result;
using anyhow::with_context;
using aio::Task;
using http::Response;
using http::Request;
using json::Value;

// ---- the mock services ------------------------------------------------------

static const std::map<std::string, std::string> kUsers = {
    {"1", R"({"id":1,"name":"Ada","tier":"gold"})"},
    {"2", R"({"id":2,"name":"Linus","tier":"basic"})"},
    {"3", R"({"id":3,"name":"Grace","tier":"gold"})"},
};
static const std::map<std::string, std::string> kOrders = {
    {"1", R"([{"sku":"keyboard","qty":1},{"sku":"monitor","qty":2}])"},
    {"2", R"([])"},
    {"3", R"([{"sku":"keyboard","qty":1},{"sku":"ghost","qty":1}])"},
};
static const std::map<std::string, int> kStock = {{"keyboard", 14}, {"monitor", 3}};
static const std::map<std::string, double> kPrice = {{"keyboard", 49.5}, {"monitor", 199.0}};

Response json_ok(std::string body) { return {200, std::move(body)}; }
Response not_found(std::string what) { return {404, std::format("no such {}", what)}; }

Task<Response> users_service(Request r) {
  auto id = r.path().substr(std::strlen("/users/"));
  co_await aio::sleep_for(20ms);
  auto it = kUsers.find(id);
  co_return it == kUsers.end() ? not_found("user") : json_ok(it->second);
}
Task<Response> orders_service(Request r) {
  co_await aio::sleep_for(30ms);
  auto it = kOrders.find(r.query("user"));
  co_return it == kOrders.end() ? json_ok("[]") : json_ok(it->second);
}
Task<Response> inventory_service(Request r) {
  auto sku = r.path().substr(std::strlen("/stock/"));
  co_await aio::sleep_for(80ms);   // the slow one
  if (sku == "ghost") co_return Response{503, "inventory shard is down"};
  auto it = kStock.find(sku);
  co_return it == kStock.end() ? not_found("sku") : json_ok(std::format(R"({{"sku":"{}","available":{}}})", sku, it->second));
}
Task<Response> pricing_service(Request r) {
  auto sku = r.path().substr(std::strlen("/price/"));
  co_await aio::sleep_for(50ms);
  auto it = kPrice.find(sku);
  double base = it == kPrice.end() ? 0 : it->second;
  co_return it == kPrice.end() ? not_found("price") : json_ok(std::format(R"({{"price":{}}})", r.query("tier") == "gold" ? base * 0.9 : base));
}

struct Ports { uint16_t users, orders, inventory, pricing; };

// ---- the gateway ------------------------------------------------------------

// Price and stock of one order line. Two requests in flight at once.
struct Line { std::string sku; int qty; int available; double total; };

Task<Result<Line>> order_line(Ports p, std::string tier, Value order) {
  std::string sku = order.find("sku")??.as_string()??;          // two lookups, either may fail
  int qty = int(order.find("qty")??.as_number()??);
  Value stock = http::get_json(p.inventory, "/stock/" + sku).co_await??;
  Value price = http::get_json(p.pricing, "/price/" + sku + "?tier=" + tier).co_await??;
  co_return Line{sku, qty, int(stock.find("available")??.as_number()??), qty * price.find("price")??.as_number()??};
}

Task<Result<Value>> dashboard(Ports p, std::string id) {
  Value user = (http::get_json(p.users, "/users/" + id).co_await | context("loading the user"))??;
  std::string name = user.find("name")??.as_string()??;
  std::string tier = user.find("tier")??.as_string()??;

  Value orders = (http::get_json(p.orders, "/orders?user=" + id).co_await | with_context([&] { return "loading orders of " + name; }))??;
  json::Array list = orders.as_array()??;

  std::vector<Task<Result<Line>>> lines;
  for (const Value &o : list)
    lines.push_back(order_line(p, tier, o));
  auto done = aio::when_all(std::move(lines)).co_await;   // all lines concurrently

  json::Array out;
  double total = 0;
  for (auto &line : done) {
    Line l = (std::move(line) | with_context([&] { return "building the dashboard for " + name; }))??;
    l.total = std::round(l.total * 100) / 100;
    total += l.total;
    out.push_back(json::Object{{"sku", l.sku}, {"qty", l.qty}, {"in_stock", l.available >= l.qty}, {"total", l.total}});
  }
  co_return Value(json::Object{{"user", name}, {"tier", tier}, {"orders", std::move(out)}, {"total", std::round(total * 100) / 100}});
}

Task<Response> gateway_service(Ports p, Request r) {
  auto id = r.path().substr(std::strlen("/dashboard/"));
  Result<Value> res = co_await dashboard(p, id);
  if (res) co_return json_ok(res->dump());
  // Map the error to a status the way a real gateway would: the root HTTP status wins.
  int code = 502;
  if (auto *s = res.error().downcast_ref<http::Status>(); s && s->code == 404) code = 404;
  co_return Response{code, std::format("{:#}", res.error())};
}

// ---- main: start everything, then act as the client ---------------------------

Result<uint16_t> start(aio::Listener &l, http::Handler h) {
  l = aio::Listener::bind_any()??;
  aio::spawn(http::serve(l, std::move(h)));
  return l.port();
}

Task<Result<void>> client(uint16_t gateway_port) {
  for (const char *id : {"1", "2", "3", "99"}) {
    auto t0 = aio::Clock::now();
    auto r = co_await http::get(gateway_port, std::string("/dashboard/") + id);
    auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(aio::Clock::now() - t0).count();
    std::printf("GET /dashboard/%-2s  (%3ld ms)  ", id, long(ms));
    if (r) std::printf("200 %s\n", r->body.c_str());
    else {
      auto *s = r.error().downcast_ref<http::Status>();
      std::printf("%d %s\n", s ? s->code : 0, s ? s->text.c_str() : r.error().message().c_str());
    }
  }
  co_return {};
}

Result<void> run() {
  aio::Listener lu, lo, li, lp, lg;
  Ports p{start(lu, users_service)??, start(lo, orders_service)??,
          start(li, inventory_service)??, start(lp, pricing_service)??};
  uint16_t gw = start(lg, [p](Request r) { return gateway_service(p, std::move(r)); })??;
  return aio::block_on(client(gw));
}

int main() {
  if (auto r = run(); !r) {
    std::fprintf(stderr, "error: %s\n", std::format("{:?}", r.error()).c_str());
    return 1;
  }
}
