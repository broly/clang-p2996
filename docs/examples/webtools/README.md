# webtools — примеры для `??` и `.co_await`

Пять программ, которые показывают новые возможности форка на «настоящих» задачах:
корутины, асинхронный сетевой ввод-вывод, `std::expected`, цепочки операций и
цепочки ошибок в стиле `anyhow`.

| Программа | Что показывает |
|---|---|
| `gateway.cpp` | «Backend for frontend»: четыре мок-микросервиса и шлюз, который их опрашивает цепочкой `get_json(...).co_await??`, параллельно (`when_all`) собирает данные по строкам заказа и превращает ошибку любого шага в осмысленный HTTP-ответ. Всё в одном процессе, на одном event loop (epoll). |
| `fetch_tool.cpp` | Параллельный загрузчик: манифест → пул воркеров → скачивание с ретраями и экспоненциальной паузой → проверка размера и контрольной суммы. Один из файлов нестабилен (503 дважды), один недоступен совсем. |
| `chains.cpp` | Вертикальные цепочки в стиле Rust: `api.login(..).context(..).co_await??.profile().co_await??.organization().co_await??.repo(..).co_await??.ci().co_await??`. Три сценария: глубокая асинхронная цепочка (6 вариантов успеха/сбоя на разных шагах), смешанная цепочка из асинхронных и обычных шагов (`.download().co_await??.verify()??.install(..)??`) и параллельные цепочки по репозиториям. |
| `pulse.cpp` | Утилита-сводка по городам: геокодинг → прогноз → курс валюты, города запрашиваются параллельно, результат печатается деревом; город, который не получился, остаётся веткой с цепочкой ошибки (на каком шаге и почему). Данные с мок-сервиса в том же процессе. |
| `config_lint.cpp` | Линтер JSON-конфигов без корутин: `??` на трёх видах операндов — `json::Ref` (через `std::try_traits`), `std::optional` и `anyhow::Result`; сообщения об ошибках содержат путь (`in "upstreams": upstreams[1]: expected host:port`). |

Общие заголовки: `aio.hpp` (Task, epoll, таймеры, сокеты, `when_all`), `http.hpp`
(клиент и сервер HTTP/1.1), `json.hpp` (JSON-значение и парсер), `anyhow.hpp`
(аналог Rust `anyhow`, тот же, что в `docs/examples/`). Внешних зависимостей нет:
только libstdc++ 13+ (нужен `<expected>`, `<format>`, `<coroutine>`) и Linux.
Сетевая часть работает через loopback, интернет не нужен.

## Как выглядит код

Вертикальная цепочка (`pulse.cpp`):

```c++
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
```
`.context("...")` — метод `Task<Result<T>>` (аналог `.await.context(...)?` в Rust), он ставится
перед `.co_await`. clang-format эти цепочки переформатирует: оборачивайте их в
`// clang-format off` / `on`.


```c++
// gateway.cpp: пять последовательных шагов, любая ошибка выходит из функции
Task<Result<Value>> dashboard(Ports p, std::string id) {
  Value user   = (http::get_json(p.users, "/users/" + id).co_await | context("loading the user"))??;
  std::string name = user.find("name")??.as_string()??;
  Value orders = http::get_json(p.orders, "/orders?user=" + id).co_await??;
  ...
}

// config_lint.cpp: цепочка поисков, каждый шаг может провалиться
double port = server.find("port")??.as_number()??;
```

## Сборка

Нужен компилятор из этого форка (ветка `claude/admiring-mendel-tti5sv` содержит обе
фичи: `-ferror-propagation` и `-fpostfix-coawait`). Если у вас его ещё нет:

```bash
git clone -b claude/admiring-mendel-tti5sv https://github.com/broly/clang-p2996
cmake -S clang-p2996/llvm -B build -G Ninja \
  -DCMAKE_BUILD_TYPE=Release -DLLVM_ENABLE_ASSERTIONS=ON \
  -DLLVM_ENABLE_PROJECTS=clang -DLLVM_TARGETS_TO_BUILD=X86 \
  -DBUILD_SHARED_LIBS=ON -DLLVM_USE_LINKER=lld \
  -DCMAKE_SHARED_LINKER_FLAGS_RELEASE=-Wl,-z,undefs
ninja -C build clang clang-resource-headers
```

(`-z,undefs` нужен из-за уже существующей особенности форка: `libclangAST.so`
ссылается на символы из libclangParse. Сборка занимает порядка часа на 4 ядрах.)

Затем примеры:

```bash
cd webtools
CLANG=/путь/к/build/bin/clang++ ./build.sh            # все три, -O1
CLANG=/путь/к/build/bin/clang++ ./build.sh -O2 gateway   # одна программа, другая оптимизация
```

`build.sh` просто вызывает `clang++ -std=c++23 -ferror-propagation -fpostfix-coawait`.

## Запуск и ожидаемый вывод

```bash
build/gateway
```
```
GET /dashboard/1   (181 ms)  200 {"orders":[{"in_stock":true,"qty":1,"sku":"keyboard","total":44.55},{"in_stock":true,"qty":2,"sku":"monitor","total":358.2}],"tier":"gold","total":402.75,"user":"Ada"}
GET /dashboard/2   ( 50 ms)  200 {"orders":[],"tier":"basic","total":0,"user":"Linus"}
GET /dashboard/3   (181 ms)  502 building the dashboard for Grace: GET :40499/stock/ghost: HTTP 503 inventory shard is down
GET /dashboard/99  ( 20 ms)  404 loading the user: GET :43493/users/99: HTTP 404 no such user
```
Обратите внимание: у шлюза 181 мс при суммарных задержках сервисов 20+30+80+50 мс на
каждую строку, строки идут параллельно. Статус 404 для пользователя `99` определяется
через `err.downcast_ref<http::Status>()` на самом дне цепочки контекстов. (Порты
в тексте ошибок меняются от запуска к запуску.)

```bash
build/fetch_tool        # 3 воркера; можно задать число: build/fetch_tool 6
```
```
6 files, 3 workers
  flaky.json attempt 1 failed (HTTP 503 try again later), retrying
  ...
file              bytes       ms  result
data.bin         900000      126  ok
flaky.json         5000      212  ok
gone.dat              -      186  FAILED: downloading gone.dat (attempt 3 of 3): HTTP 503 try again later
...
3454200 bytes in 342 ms, 1 failed
```
Код возврата 1, если что-то не скачалось.

```bash
build/config_lint                  # встроенные примеры
build/config_lint my.json other.json
```
```
good           ok
no-port        in "server": missing or mistyped JSON key 'port'
bad-cert       in "server": certificate 'site.crt' is not a .pem file
bad-upstream   in "upstreams": upstreams[1]: expected host:port
broken         not valid JSON: expected '"' at offset 22
```

```bash
build/chains
build/pulse                       # все города по умолчанию
build/pulse Berlin "New York" Atlantis
```
`pulse` печатает так (прогноз синтетический, это мок; курсы и города фиксированы):
```
pulse: 7 cities in 137 ms
├─ Berlin (DE)
│  ├─ now: 1°C, rain
│  ├─ forecast
│  │  ├─ Mon    3° /  -1°  snow
│  │  └─ ...
│  └─ 100 USD = 92.0 EUR
├─ ✗ Cairo
│  └─ fetching the exchange rate
│     └─ GET :45401/rates?to=EGP
│        └─ HTTP 404 no rate for EGP
├─ ✗ Oslo
│  └─ fetching the forecast
│     └─ GET :45401/forecast?lat=59.9&lon=10.7
│        └─ HTTP 503 forecast backend is down
└─ ✗ Atlantis
   └─ looking the city up
      └─ ...
```

Настоящие API (погода, валюты) эти программы не опрашивают: HTTP-клиент здесь умеет только
открытый HTTP на loopback, без TLS. Чтобы подключить реальный сервис, нужен HTTPS (например,
через libcurl или OpenSSL), а код цепочек останется прежним.

## Что проверено

Все пять программ собраны и запущены на -O0, -O1 и -O2, под valgrind (`-O0`): ошибок
памяти нет. Нагрузочных и сетевых тестов вне loopback не было. Время в выводах
зависит от машины.

## Подводные камни, которые встретились при написании

Полный список ограничений форка: `docs/limitations.md` в репозитории. Здесь только то, что
реально задело эти примеры.

- **Результат `a??` — копия (prvalue), а не ссылка на содержимое** (EP-1). Поэтому
  `json::Value` — дешёвая иммутабельная ручка на `shared_ptr`, и копировать его можно сколько
  угодно.
- **Висячие «вью» в цепочке** (EP-11). В `a??.view()??` временный результат `a??` умирает
  внутри второго `??`; если `view()` возвращает указатель/`string_view` в него, это UB.
  Отсюда устройство `json::Ref<T>`: он хранит `shared_ptr` на документ и всегда безопасен.
  Если вы пишете свои «вью»-типы для `try_traits`, делайте так же либо называйте
  промежуточные значения.
- **Нельзя в функциях с выводимым возвращаемым типом** (`auto`): везде явно указаны типы.
- **`co_await x??` значит `co_await (x??)`**: для цепочек есть `x.co_await??`.
- **`??` не работает в `constexpr` на пути ошибки** (EP-3) — в примерах не используется.

## Структура проекта

```
webtools/
  README.md  build.sh
  anyhow.hpp aio.hpp json.hpp http.hpp
  gateway.cpp fetch_tool.cpp config_lint.cpp chains.cpp pulse.cpp
```
