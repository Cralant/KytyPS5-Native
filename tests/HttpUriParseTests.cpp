#include "common/abi.h"
#include "libs/network.h"
#include "loader/symbolDatabase.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>

namespace Libs::LibHttp {
void InitNet_1_Http(Loader::SymbolDatabase *symbols);
}

namespace {

struct SceHttpUriElement {
  int opaque = 0;
  char *scheme = nullptr;
  char *username = nullptr;
  char *password = nullptr;
  char *hostname = nullptr;
  char *path = nullptr;
  char *query = nullptr;
  char *fragment = nullptr;
  uint16_t port = 0;
  uint8_t reserved[10]{};
};

int failures = 0;

#define CHECK(condition)                                                       \
  do {                                                                         \
    if (!(condition)) {                                                        \
      std::fprintf(stderr, "HttpUriParseTests:%d: %s\n", __LINE__,             \
                   #condition);                                                \
      failures++;                                                              \
    }                                                                          \
  } while (false)

using HttpUriParse = int(KYTY_SYSV_ABI *)(SceHttpUriElement *, const char *,
                                          void *, size_t *, size_t);

using HttpUriEscape = int(KYTY_SYSV_ABI *)(char *, size_t *, size_t,
                                           const char *);

using HttpUriBuild = int(KYTY_SYSV_ABI *)(char *, size_t *, size_t,
                                          const SceHttpUriElement *, uint32_t);

template <typename T>
T GetHttpFunction(const Loader::SymbolDatabase &symbols, const char *nid) {
  const auto *record = symbols.FindByNid(nid, Loader::SymbolType::Func);
  CHECK(record != nullptr);
  return record != nullptr ? reinterpret_cast<T>(record->vaddr) : nullptr;
}

template <size_t N>
bool PointsIntoPool(const char *ptr, const std::array<char, N> &pool,
                    size_t used) {
  if (ptr == nullptr) {
    return false;
  }
  const auto address = reinterpret_cast<uintptr_t>(ptr);
  const auto begin = reinterpret_cast<uintptr_t>(pool.data());
  return address >= begin && address < begin + used;
}

void TestAbsentQuery(HttpUriParse parse) {
  constexpr char url[] = "http://example.com/path";
  size_t required = 0;
  CHECK(parse(nullptr, url, nullptr, &required, 0) == 0);

  // Four parts are absent (user, password, query, fragment): one byte each.
  const size_t expected_required =
      sizeof("http") + sizeof("example.com") + sizeof("/path") + 4;
  CHECK(required == expected_required);

  std::array<char, 64> pool{};
  SceHttpUriElement out{};
  size_t parsed_required = 0;
  CHECK(parse(&out, url, pool.data(), &parsed_required, required) == 0);
  CHECK(parsed_required == required);
  CHECK(out.query != nullptr);
  CHECK(PointsIntoPool(out.query, pool, required));
  if (out.query != nullptr) {
    CHECK(out.query[0] == '\0');
  }
}

void TestEmptyUri(HttpUriParse parse) {
  constexpr char url[] = "";
  size_t required = 0;
  CHECK(parse(nullptr, url, nullptr, &required, 0) == 0);
  CHECK(required == 7);

  std::array<char, 7> pool{};
  SceHttpUriElement out{};
  size_t parsed_required = 0;
  CHECK(parse(&out, url, pool.data(), &parsed_required, required) == 0);
  CHECK(parsed_required == required);
  CHECK(out.query != nullptr);
  CHECK(PointsIntoPool(out.query, pool, required));
  if (out.query != nullptr) {
    CHECK(out.query[0] == '\0');
  }
}

void TestPresentQuery(HttpUriParse parse) {
  constexpr char url[] = "http://example.com/path?foo=bar";
  size_t required = 0;
  CHECK(parse(nullptr, url, nullptr, &required, 0) == 0);

  std::array<char, 64> pool{};
  SceHttpUriElement out{};
  size_t parsed_required = 0;
  CHECK(parse(&out, url, pool.data(), &parsed_required, required) == 0);
  CHECK(parsed_required == required);
  CHECK(out.query != nullptr);
  CHECK(PointsIntoPool(out.query, pool, required));
  if (out.query != nullptr) {
    CHECK(std::strcmp(out.query, "?foo=bar") == 0);
  }
}

std::string BuildWith(HttpUriBuild build, const SceHttpUriElement &element,
                      uint32_t option) {
  size_t required = 0;
  CHECK(build(nullptr, &required, 0, &element, option) == 0);
  std::array<char, 256> out{};
  size_t filled = 0;
  CHECK(required <= out.size());
  CHECK(build(out.data(), &filled, required, &element, option) == 0);
  CHECK(filled == required);
  return std::string(out.data());
}

void TestBuildHonoursOption(HttpUriParse parse, HttpUriBuild build) {
  constexpr char url[] =
      "https://user:pw@gssdk1.gamesci.com.cn:8443/VersionServerImpl?x=1#frag";
  size_t required = 0;
  CHECK(parse(nullptr, url, nullptr, &required, 0) == 0);
  std::array<char, 256> pool{};
  SceHttpUriElement element{};
  CHECK(parse(&element, url, pool.data(), &required, required) == 0);

  constexpr uint32_t scheme = 0x01, hostname = 0x02, port = 0x04, path = 0x08,
                     username = 0x10, password = 0x20, query = 0x40,
                     fragment = 0x80;

  CHECK(BuildWith(build, element, scheme) == "https://");
  CHECK(BuildWith(build, element, hostname) == "gssdk1.gamesci.com.cn");
  CHECK(BuildWith(build, element, port) == "8443");
  CHECK(BuildWith(build, element, path) == "/VersionServerImpl");
  CHECK(BuildWith(build, element, username) == "user");
  CHECK(BuildWith(build, element, password) == "pw");
  CHECK(BuildWith(build, element, query) == "?x=1");
  CHECK(BuildWith(build, element, fragment) == "#frag");
  CHECK(BuildWith(build, element, scheme | hostname) ==
        "https://gssdk1.gamesci.com.cn");
  CHECK(BuildWith(build, element, hostname | path) ==
        "gssdk1.gamesci.com.cn/VersionServerImpl");
  CHECK(BuildWith(build, element, hostname | port) ==
        "gssdk1.gamesci.com.cn:8443");

  CHECK(BuildWith(build, element, 0xff) == url);
  CHECK(BuildWith(build, element, 0) == url);
}

struct Parsed {
  int result = 0;
  size_t require = 0;
  std::array<char, 256> pool{};
  SceHttpUriElement element{};
};

Parsed Parse(HttpUriParse parse, const char *url) {
  Parsed p;
  p.result = parse(&p.element, url, p.pool.data(), &p.require, p.pool.size());
  return p;
}

bool Is(const Parsed &p, const char *scheme, const char *user,
        const char *password, const char *host, int port, const char *path,
        const char *query, const char *fragment) {
  const auto &e = p.element;
  return p.result == 0 && std::strcmp(e.scheme, scheme) == 0 &&
         std::strcmp(e.username, user) == 0 &&
         std::strcmp(e.password, password) == 0 &&
         std::strcmp(e.hostname, host) == 0 && e.port == port &&
         std::strcmp(e.path, path) == 0 && std::strcmp(e.query, query) == 0 &&
         std::strcmp(e.fragment, fragment) == 0;
}

// Sizes a PS5 asked for in a payload process: the first 11.60 (xXPBSXx, AnyPS5
// PR 28769), the others 13.60 (orezraey, PR 9058).
void TestRequiredSizes(HttpUriParse parse) {
  const auto size = [parse](const char *url) {
    size_t required = 0;
    CHECK(parse(nullptr, url, nullptr, &required, 0) == 0);
    return required;
  };
  CHECK(size("http://user@host:81/p?q#f") == 25);
  CHECK(size("HTTP://Example.com/") == 0x17);
  CHECK(size("example.com/a") == 0x14);
  CHECK(size("/path/only?q") == 0x13);
  CHECK(size("//host/x") == 0xd);
}

// Parts a PS5 found (13.60, a payload process, orezraey, AnyPS5 PR 9058).
void TestParts(HttpUriParse parse, HttpUriBuild build) {
  CHECK(Is(Parse(parse, "https://example.com/"), "https", "", "", "example.com",
           443, "/", "", ""));
  CHECK(Is(Parse(parse, "HTTP://example.com"), "HTTP", "", "", "example.com",
           80, "", "", ""));
  CHECK(Is(Parse(parse, "httpsx://h/"), "httpsx", "", "", "h", 443, "/", "", ""));
  CHECK(Is(Parse(parse, "ftp://h:/"), "ftp", "", "", "h", 0, "/", "", ""));
  CHECK(Is(Parse(parse, "http://h:/"), "http", "", "", "h", 80, "/", "", ""));
  CHECK(Is(Parse(parse, "not a url"), "", "", "", "not", 0, " a url", "", ""));
  CHECK(Is(Parse(parse, "http://bad host/"), "http", "", "", "bad", 80, " host/",
           "", ""));
  CHECK(Is(Parse(parse, "http://u@h@i/"), "http", "u", "", "h", 80, "@i/", "",
           ""));
  CHECK(Is(Parse(parse, "http://h:65536/"), "http", "", "", "h", 0, "/", "", ""));
  constexpr int InvalidUrl = static_cast<int>(0x80433060u);
  for (const char *url : {"http://h:65537/", "http://h:123456/", "http://h:8a/",
                          "http://h:80?q", "http://[::1/"}) {
    CHECK(Parse(parse, url).result == InvalidUrl);
  }
  CHECK(Is(Parse(parse, "-x://h/"), "-x", "", "", "h", 0, "/", "", ""));
  CHECK(Is(Parse(parse, "-a/b"), "", "", "", "-a", 0, "/b", "", ""));
  CHECK(Is(Parse(parse, "mailto:x"), "mailto", "", "", "x", 0, "", "", ""));
  CHECK(Is(Parse(parse, "http://user:pa:ss@h/"), "http", "user", "pa:ss", "h",
           80, "/", "", ""));
  CHECK(Is(Parse(parse, "/path/only?q"), "", "", "", "", 0, "/path/only", "?q",
           ""));
  CHECK(Parse(parse, "mailto:x").element.opaque == 1);
  CHECK(Parse(parse, "example.com/a").element.opaque == 1);
  CHECK(Parse(parse, "//host/x").element.opaque == 0);

  // What was parsed is built again as it was, without the port nobody named.
  for (const char *url :
       {"https://example.com/a?b#c", "http://example.com:8080", "mailto:a@b",
        "mailto:x", "example.com/x", "not a url", "//h/p", "", "file:///x"}) {
    CHECK(BuildWith(build, Parse(parse, url).element, 0xff) == url);
  }
}

// A pool that is too small: an error, and the size stays the caller's (a PS5,
// 11.60, xXPBSXx, AnyPS5 PR 28769; it also writes the parts that fit).
void TestSmallPool(HttpUriParse parse) {
  constexpr char url[] = "http://user@host:81/p?q#f"; // 5 + 5 + 1 + 5 + 3 + 3 + 3
  std::array<char, 32> pool{};
  for (const size_t size : {size_t{0}, size_t{1}, size_t{8}, size_t{24}}) {
    SceHttpUriElement out{};
    size_t required = 0xabab;
    pool.fill('x');
    CHECK(parse(&out, url, pool.data(), &required, size) ==
          static_cast<int>(0x80431022u));
    CHECK(required == 0xabab);
    CHECK(pool[size] == 'x');
  }
  SceHttpUriElement out{};
  size_t required = 0;
  CHECK(parse(&out, url, pool.data(), &required, 25) == 0 && required == 25);
}

// NOT CONFIRMED on a console (G348): this pins what Kyty does with a buffer that
// is too small.
void TestEscape(HttpUriEscape escape) {
  std::array<char, 64> out{};
  size_t required = 0;
  CHECK(escape(out.data(), &required, out.size(), "x y&z") == 0);
  CHECK(required == 10 && std::strcmp(out.data(), "x%20y%26z") == 0);
  CHECK(escape(nullptr, &required, 0, "save game") == 0 && required == 12);

  const auto small = [&](size_t size, const char *expected) {
    out.fill('x');
    required = 0xabab;
    CHECK(escape(out.data(), &required, size, "save game") ==
          static_cast<int>(0x80431022u));
    CHECK(required == 0xabab);
    const size_t length = std::strlen(expected);
    CHECK(std::memcmp(out.data(), expected, length) == 0 && out[length] == 'x');
  };
  small(3, "sav");
  small(6, "save");
  small(11, "save%20game");
}

// Cyberpunk 2077 (PPSA03974) creates a template with a NULL user agent.
void TestTemplateWithoutUserAgent() {
  using namespace Libs::Network;
  Initialize();
  const int pool = Net::NetPoolCreate("http", 0x10000, 0);
  const int ssl = Ssl::SslInit(0x10000);
  const int http = Http::HttpInit(pool, ssl, 0x10000);
  CHECK(Http::HttpCreateTemplate(http, nullptr, 2, 1) > 0);
  Shutdown();
}

} // namespace

int main() {
  Loader::SymbolDatabase symbols;
  Libs::LibHttp::InitNet_1_Http(&symbols);
  const auto parse = GetHttpFunction<HttpUriParse>(symbols, "IWalAn-guFs");
  const auto build = GetHttpFunction<HttpUriBuild>(symbols, "5LZA+KPISVA");
  const auto escape = GetHttpFunction<HttpUriEscape>(symbols, "YuOW3dDAKYc");
  if (parse == nullptr || build == nullptr || escape == nullptr) {
    return 1;
  }
  TestBuildHonoursOption(parse, build);
  TestAbsentQuery(parse);
  TestEmptyUri(parse);
  TestPresentQuery(parse);
  TestRequiredSizes(parse);
  TestParts(parse, build);
  TestSmallPool(parse);
  TestEscape(escape);
  TestTemplateWithoutUserAgent();
  return failures == 0 ? 0 : 1;
}
