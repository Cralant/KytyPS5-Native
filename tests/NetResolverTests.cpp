#include "common/abi.h"
#include "common/emulatorConfig.h"
#include "libs/errno.h"
#include "libs/network.h"
#include "loader/symbolDatabase.h"

#include <gtest/gtest.h>

#include <array>
#include <cstdint>
#include <cstdlib>
#include <cstring>

namespace Libs::LibNet {
void InitNet_1_Net(Loader::SymbolDatabase *symbols);
}

namespace Libs::LibSsl {
void InitNet_1_Ssl(Loader::SymbolDatabase *symbols);
}

namespace Libs {
void InitLibKernel_1(Loader::SymbolDatabase *symbols);
}

namespace {

namespace Network = Libs::Network;
using Network::Net::NetResolverInfo;

using StartNtoa = int(KYTY_SYSV_ABI *)(int, const char *, uint32_t *, int, int,
                                       int);
using StartNtoaMultipleRecords = int(KYTY_SYSV_ABI *)(int, const char *,
                                                      NetResolverInfo *, int,
                                                      int, int);
using SslGetMemoryPoolStats =
    int(KYTY_SYSV_ABI *)(int, Network::Net::NetMemoryPoolStats *);

class NetResolverTest : public testing::Test {
protected:
  void SetUp() override {
    Libs::LibNet::InitNet_1_Net(&symbols);
    ntoa = Function<StartNtoa>("Nd91WaWmG2w");
    multiple = Function<StartNtoaMultipleRecords>("RCCY01Xd+58");
    ASSERT_NE(ntoa, nullptr);
    ASSERT_NE(multiple, nullptr);
    Network::Initialize();
    rid = Network::Net::NetResolverCreate(
        "resolver", Network::Net::NetPoolCreate("net", 0x10000, 0), 0);
    ASSERT_GE(rid, 0);
  }

  void TearDown() override { Network::Shutdown(); }

  template <typename T> T Function(const char *nid) const {
    const auto *record = symbols.FindByNid(nid, Loader::SymbolType::Func);
    return record != nullptr ? reinterpret_cast<T>(record->vaddr) : nullptr;
  }

  Loader::SymbolDatabase symbols;
  StartNtoa ntoa = nullptr;
  StartNtoaMultipleRecords multiple = nullptr;
  int rid = -1;
};

TEST_F(NetResolverTest, MultipleRecordsStoresAddressLiteral) {
  NetResolverInfo info;
  std::memset(&info, 0xff, sizeof(info));
  ASSERT_EQ(multiple(rid, "10.1.2.3", &info, 0, 0, 0), 0);

  NetResolverInfo expected{};
  expected.addrs[0].addr = 0x0302010au;
  expected.addrs[0].af = 2;
  expected.records = 1;
  expected.dns4records = 1;
  EXPECT_EQ(std::memcmp(&info, &expected, sizeof(info)), 0);
}

TEST_F(NetResolverTest, MultipleRecordsResolvesHostName) {
  NetResolverInfo info{};
  ASSERT_EQ(multiple(rid, "localhost", &info, 0, 0, 0), 0);
  ASSERT_GE(info.records, 1);
  EXPECT_LE(info.records, 10);
  EXPECT_GE(info.dns4records, info.records);
  EXPECT_EQ(info.addrs[0].addr, 0x0100007fu);
  for (int i = 0; i < info.records; i++) {
    EXPECT_EQ(info.addrs[i].af, 2);
  }
}

TEST_F(NetResolverTest, MultipleRecordsRejectsBadArguments) {
  NetResolverInfo info{};
  EXPECT_EQ(multiple(rid, "10.1.2.3", nullptr, 0, 0, 0),
            Network::NET_ERROR_EINVAL);
  EXPECT_EQ(multiple(rid, nullptr, &info, 0, 0, 0), Network::NET_ERROR_EINVAL);
  EXPECT_EQ(multiple(rid + 1, "10.1.2.3", &info, 0, 0, 0),
            Network::NET_ERROR_EBADF);
}

TEST_F(NetResolverTest, NtoaStoresFirstAddress) {
  uint32_t addr = 0;
  ASSERT_EQ(ntoa(rid, "10.1.2.3", &addr, 0, 0, 0), 0);
  EXPECT_EQ(addr, 0x0302010au);
  ASSERT_EQ(ntoa(rid, "localhost", &addr, 0, 0, 0), 0);
  EXPECT_EQ(addr, 0x0100007fu);
}

TEST_F(NetResolverTest, BooleanSocketOptions) {
  const auto check = [](int family, int level, int option) {
    const int s = Network::Net::Socket(family, 1, 6);
    ASSERT_GE(s, 0);
    for (const int enabled : {1, 0}) {
      EXPECT_EQ(Network::Net::Setsockopt(s, level, option, &enabled, sizeof(enabled)), 0);
      int value = -1;
      uint32_t length = sizeof(value);
      EXPECT_EQ(Network::Net::Getsockopt(s, level, option, &value, &length), 0);
      EXPECT_EQ(value != 0, enabled != 0);
    }
    EXPECT_EQ(Network::Net::SocketClose(s), 0);
  };
  check(2, 0xffff, 0x4); // SO_REUSEADDR
  check(28, 41, 27);     // IPV6_V6ONLY
}

// obSCEne's log of a PS5 (12.40): the sender's address is cut to the room there is and the datagram is delivered; a record
// of 8 bytes is refused as an address to send to.
TEST_F(NetResolverTest, AddressRecordsOfAnotherSize) {
  const int sender = Network::Net::Socket(2, 2, 0);
  const int receiver = Network::Net::Socket(2, 2, 0);
  ASSERT_GE(sender, 0);
  ASSERT_GE(receiver, 0);
  std::array<uint8_t, 16> address{16, 2, 0, 0, 127, 0, 0, 1};
  ASSERT_EQ(Network::Net::Bind(receiver, address.data(), address.size()), 0);
  uint32_t size = address.size();
  ASSERT_EQ(Network::Net::Getsockname(receiver, address.data(), &size), 0);
  EXPECT_EQ(size, 16u);

  const std::array<char, 13> text{'a', ' ', 'd', 'a', 't', 'a', 'g', 'r', 'a', 'm', ' ', '1', '3'};
  for (const uint32_t room : {0u, 4u, 8u, 16u, 32u}) {
    ASSERT_EQ(Network::Net::Sendto(sender, text.data(), text.size(), 0, address.data(), 16), 13);
    std::array<char, 64> data{};
    std::array<uint8_t, 32> from;
    from.fill(0xa5);
    size = room;
    EXPECT_EQ(Network::Net::Recvfrom(receiver, data.data(), data.size(), 0, from.data(), &size), 13) << room;
    EXPECT_EQ(std::memcmp(data.data(), text.data(), text.size()), 0) << room;
    const uint32_t written = room < 16 ? room : 16;
    EXPECT_EQ(size, written);
    const std::array<uint8_t, 8> known{16, 2, from[2], from[3], 127, 0, 0, 1};
    EXPECT_EQ(std::memcmp(from.data(), known.data(), written < 8 ? written : 8), 0) << room;
    for (size_t i = written; i < from.size(); i++) {
      EXPECT_EQ(from[i], 0xa5) << room << " " << i;
    }
  }

  size = 4;
  std::array<uint8_t, 8> name;
  name.fill(0xa5);
  EXPECT_EQ(Network::Net::Getsockname(receiver, name.data(), &size), 0);
  EXPECT_EQ(size, 4u);
  EXPECT_EQ(name[1], 2);
  EXPECT_EQ(name[4], 0xa5);

  for (const uint32_t short_size : {0u, 2u, 8u, 15u}) {
    EXPECT_EQ(Network::Net::Sendto(sender, text.data(), text.size(), 0, address.data(), short_size), -1) << short_size;
    EXPECT_EQ(*Libs::Posix::GetErrorAddr(), Libs::Posix::POSIX_EINVAL) << short_size;
  }
  EXPECT_EQ(Network::Net::SocketClose(sender), 0);
  EXPECT_EQ(Network::Net::SocketClose(receiver), 0);
}

TEST_F(NetResolverTest, OfflineBlocksExternalDnsAndSockets) {
  const char *connected = std::getenv("KYTY_NET_CONNECTED");
  if (connected != nullptr && connected[0] == '1') {
    GTEST_SKIP() << "KYTY_NET_CONNECTED=1 is set";
  }
  ASSERT_FALSE(Config::IsNetworkConnected());

  NetResolverInfo info{};
  EXPECT_EQ(multiple(rid, "example.com", &info, 0, 0, 0),
            Network::NET_ERROR_ENETDOWN);
  EXPECT_EQ(info.records, 0);

  uint32_t addr = 0;
  EXPECT_EQ(ntoa(rid, "api.example.com", &addr, 0, 0, 0),
            Network::NET_ERROR_ENETDOWN);

  const int tcp = Network::Net::Socket(2, 1, 6);
  ASSERT_GE(tcp, 0);
  const std::array<uint8_t, 16> remote_https{16, 2, 0x01, 0xbb, 198, 51, 100, 1};
  EXPECT_EQ(Network::Net::Connect(tcp, remote_https.data(), remote_https.size()), -1);
  EXPECT_EQ(*Libs::Posix::GetErrorAddr(), Libs::Posix::POSIX_ENETUNREACH);
  EXPECT_EQ(Network::Net::SocketClose(tcp), 0);

  const int udp = Network::Net::Socket(2, 2, 0);
  ASSERT_GE(udp, 0);
  // Wildcard bind is constrained to 127.0.0.1 while offline so no LAN port is exposed.
  std::array<uint8_t, 16> any_addr{16, 2, 0, 0, 0, 0, 0, 0};
  EXPECT_EQ(Network::Net::Bind(udp, any_addr.data(), any_addr.size()), 0);
  std::array<uint8_t, 16> bound_addr{};
  uint32_t bound_len = bound_addr.size();
  EXPECT_EQ(Network::Net::Getsockname(udp, bound_addr.data(), &bound_len), 0);
  EXPECT_EQ(bound_addr[4], 127);
  EXPECT_EQ(bound_addr[5], 0);
  EXPECT_EQ(bound_addr[6], 0);
  EXPECT_EQ(bound_addr[7], 1);

  // Explicit non-loopback bind is rejected while offline.
  const int udp2 = Network::Net::Socket(2, 2, 0);
  ASSERT_GE(udp2, 0);
  const std::array<uint8_t, 16> non_loopback{16, 2, 0, 0, 198, 51, 100, 1};
  EXPECT_EQ(Network::Net::Bind(udp2, non_loopback.data(), non_loopback.size()), -1);
  EXPECT_EQ(*Libs::Posix::GetErrorAddr(), Libs::Posix::POSIX_ENETDOWN);
  EXPECT_EQ(Network::Net::SocketClose(udp2), 0);

  // A socket without a peer keeps the host's own error: nothing would have left this PC.
  const int unconnected = Network::Net::Socket(2, 1, 0);
  ASSERT_GE(unconnected, 0);
  EXPECT_EQ(Network::Net::Sendto(unconnected, "x", 1, 0x20000, nullptr, 0), -1); // (no SIGPIPE)
  EXPECT_EQ(*Libs::Posix::GetErrorAddr(), Libs::Posix::POSIX_EPIPE);
  EXPECT_EQ(Network::Net::SocketClose(unconnected), 0);

  // UPnP SSDP multicast 239.255.255.250:1900 sendto is blocked while offline.
  const std::array<uint8_t, 16> ssdp{16, 2, 0x07, 0x6c, 239, 255, 255, 250};
  const char probe[] = "M-SEARCH * HTTP/1.1\r\n";
  EXPECT_EQ(Network::Net::Sendto(udp, probe, sizeof(probe) - 1, 0, ssdp.data(), ssdp.size()), -1);
  EXPECT_EQ(*Libs::Posix::GetErrorAddr(), Libs::Posix::POSIX_ENETUNREACH);
  EXPECT_EQ(Network::Net::SocketClose(udp), 0);
}

TEST_F(NetResolverTest, SslMemoryPoolStatsReportInitPoolSize) {
  Libs::LibSsl::InitNet_1_Ssl(&symbols);
  const auto get_stats = Function<SslGetMemoryPoolStats>("-PoIzr3PEk0");
  ASSERT_NE(get_stats, nullptr);
  const int ssl = Network::Ssl::SslInit(0x24000);
  Network::Net::NetMemoryPoolStats stats;
  std::memset(&stats, 0xff, sizeof(stats));
  ASSERT_EQ(get_stats(ssl, &stats), 0);
  EXPECT_EQ(stats.pool_size, 0x24000u);
  EXPECT_EQ(stats.max_inuse_size, 0u);
  EXPECT_EQ(stats.current_inuse_size, 0u);
  EXPECT_EQ(stats.reserved, 0);
  ASSERT_EQ(Network::Ssl::SslTerm(ssl), 0);
  EXPECT_EQ(get_stats(ssl, nullptr), Network::SSL_ERROR_INVALID_VALUE);
  EXPECT_EQ(get_stats(ssl, &stats), Network::SSL_ERROR_INVALID_ID);
  EXPECT_EQ(stats.pool_size, 0u);
}

// KYTY_NET_CONNECTED is read once per process: run this binary once more with KYTY_NET_CONNECTED=1.
TEST_F(NetResolverTest, ClosedNetworkLooksConnectedAndBlocksEverything) {
  const char *v = std::getenv("KYTY_NET_CONNECTED");
  if (v == nullptr || v[0] != '1') {
    GTEST_SKIP() << "needs KYTY_NET_CONNECTED=1";
  }
  int state = -1;
  EXPECT_EQ(Network::NetCtl::NetCtlGetState(&state), 0);
  EXPECT_EQ(state, 3);
  uint32_t address = 0;
  EXPECT_EQ(ntoa(rid, "example.com", &address, 0, 0, 0), Network::NET_ERROR_RESOLVER_ETIMEDOUT);
  EXPECT_EQ(ntoa(rid, "localhost", &address, 0, 0, 0), 0);

  const int tcp = Network::Net::Socket(2, 1, 6);
  ASSERT_GE(tcp, 0);
  const std::array<uint8_t, 16> remote_https{16, 2, 0x01, 0xbb, 198, 51, 100, 1};
  EXPECT_EQ(Network::Net::Connect(tcp, remote_https.data(), remote_https.size()), -1);
  EXPECT_EQ(*Libs::Posix::GetErrorAddr(), Libs::Posix::POSIX_ENETUNREACH);
  EXPECT_EQ(Network::Net::SocketClose(tcp), 0);
}

// 28 is IPv6 to a title, as to any FreeBSD program, whatever the host's number is.
TEST_F(NetResolverTest, AddressesOfBothFamiliesBecomeText) {
  using Ntop = const char *(KYTY_SYSV_ABI *)(int, const void *, char *,
                                             uint32_t);
  Libs::InitLibKernel_1(&symbols);
  for (const char *nid : {"9vA2aW+CHuA", "5jRCs2axtr4"}) {
    const auto ntop = Function<Ntop>(nid);
    ASSERT_NE(ntop, nullptr);
    const std::array<uint8_t, 4> v4{192, 0, 2, 7};
    std::array<uint8_t, 16> v6{0x20, 0x01, 0x0d, 0xb8};
    v6[15] = 0x2a;
    std::array<char, 64> text{};
    EXPECT_EQ(ntop(2, v4.data(), text.data(), 32), text.data());
    EXPECT_STREQ(text.data(), "192.0.2.7");
    EXPECT_EQ(ntop(28, v6.data(), text.data(), 64), text.data());
    EXPECT_STREQ(text.data(), "2001:db8::2a");
    EXPECT_EQ(ntop(2, v4.data(), text.data(), 4), nullptr);
    EXPECT_EQ(ntop(10, v6.data(), text.data(), 64), nullptr);
  }
}

// ionut27001's measurement on a PS5 (12.70), AnyPS5 PR 7539.
TEST_F(NetResolverTest, ZerosBehindAnIpv6Text) {
  using Ntop = const char *(KYTY_SYSV_ABI *)(int, const void *, char *, uint32_t);
  Libs::InitLibKernel_1(&symbols);
  const auto ntop = Function<Ntop>("5jRCs2axtr4");
  ASSERT_NE(ntop, nullptr);

  std::array<uint8_t, 16> address{};
  address[15] = 1;
  std::array<char, 64> text;
  for (const uint32_t size : {4u, 5u, 46u}) {
    text.fill('Z');
    EXPECT_EQ(ntop(28, address.data(), text.data(), size), text.data());
    EXPECT_STREQ(text.data(), "::1");
    for (size_t i = 3; i < text.size(); i++) {
      EXPECT_EQ(text[i], i < size ? 0 : 'Z') << size << " " << i;
    }
  }
  text.fill('Z');
  EXPECT_EQ(ntop(2, address.data(), text.data(), 46), text.data());
  EXPECT_STREQ(text.data(), "0.0.0.0");
  EXPECT_EQ(text[8], 'Z');
}

// obSCEne's log of a PS5 (12.40), for libSceNet's call only.
TEST_F(NetResolverTest, AddressTextWithBlanksOrWithoutOutput) {
  using Pton = int(KYTY_SYSV_ABI *)(int, const char *, void *);
  Libs::InitLibKernel_1(&symbols);
  const auto net_pton = Function<Pton>("8Kcp5d-q1Uo");
  const auto posix_pton = Function<Pton>("4n51s0zEf0c");
  ASSERT_NE(net_pton, nullptr);
  ASSERT_NE(posix_pton, nullptr);

  std::array<uint8_t, 5> address;
  address.fill(0xa5);
  EXPECT_EQ(net_pton(2, "1.2.3.4 ", address.data()), 1);
  EXPECT_EQ(address, (std::array<uint8_t, 5>{1, 2, 3, 4, 0xa5}));
  EXPECT_EQ(net_pton(2, "192.168.1.1", nullptr), 1);
  EXPECT_EQ(net_pton(2, "256.1.1.1", nullptr), 0);
  address.fill(0xa5);
  for (const char *text : {"", " ", " 1.2.3.4", "1.2.3", "1.2.3.4 x"}) {
    EXPECT_EQ(net_pton(2, text, address.data()), 0) << text;
  }
  EXPECT_EQ(address[0], 0xa5);
  EXPECT_LT(net_pton(2, nullptr, address.data()), 0);
  EXPECT_EQ(posix_pton(2, "1.2.3.4 ", address.data()), 0);
  EXPECT_EQ(posix_pton(2, "1.2.3.4", address.data()), 1);
}

TEST_F(NetResolverTest, TheLastLookupsErrorCanBeAsked) {
  const auto get_error = Function<int(KYTY_SYSV_ABI *)(int, int *)>("J5i3hiLJMPk");
  ASSERT_NE(get_error, nullptr);
  int error = 0x5a5a5a5a;
  EXPECT_EQ(get_error(rid, &error), 0);
  EXPECT_EQ(error, 0);
  uint32_t address = 0;
  const int failed = ntoa(rid, "no-such-host.invalid", &address, 0, 0, 0);
  EXPECT_LT(failed, 0);
  EXPECT_EQ(get_error(rid, &error), 0);
  EXPECT_EQ(error, failed);
  EXPECT_EQ(ntoa(rid, "127.0.0.1", &address, 0, 0, 0), 0);
  EXPECT_EQ(get_error(rid, &error), 0);
  EXPECT_EQ(error, 0);
  error = 0x5a5a5a5a;
  EXPECT_LT(get_error(rid + 1, &error), 0);
  EXPECT_LT(get_error(rid, nullptr), 0);
  EXPECT_EQ(error, 0x5a5a5a5a);
}

} // namespace

int main(int argc, char **argv) {
  testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
