#include "skv/runtime/modbus_server.hpp"

#include <cstring>
#include <stdexcept>

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
using socklen_t = int;
using sock_t = SOCKET;
#define SKV_INVALID INVALID_SOCKET
#define SKV_CLOSE closesocket
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/socket.h>
#include <unistd.h>
using sock_t = int;
#define SKV_INVALID (-1)
#define SKV_CLOSE ::close
#endif

namespace skv::rt {

namespace {
constexpr int kRegs = 200;

#ifdef _WIN32
struct WsaInit {
  WsaInit() { WSADATA d; WSAStartup(MAKEWORD(2, 2), &d); }
} wsaInit;
#endif

bool recvAll(intptr_t s, uint8_t* buf, size_t n) {
  size_t got = 0;
  while (got < n) {
    int r = ::recv(static_cast<sock_t>(s), reinterpret_cast<char*>(buf + got), int(n - got), 0);
    if (r <= 0) return false;
    got += size_t(r);
  }
  return true;
}

std::vector<uint8_t> exception(uint8_t fc, uint8_t code) { return {uint8_t(fc | 0x80), code}; }
uint16_t be16(const uint8_t* p) { return uint16_t((p[0] << 8) | p[1]); }
void put16(std::vector<uint8_t>& v, uint16_t x) { v.push_back(uint8_t(x >> 8)); v.push_back(uint8_t(x & 0xff)); }
}  // namespace

std::vector<uint16_t> ModbusTcpServer::snapshot() const {
  std::vector<uint16_t> r(kRegs, 0);
  auto c = table_.control();
  auto s = table_.status();
  r[0] = uint16_t((c.trigger ? 1 : 0) | (c.resultAck ? 2 : 0) | (c.clearError ? 4 : 0));
  r[1] = uint16_t(c.jobNumber);
  for (size_t i = 0; i < 16 && i < c.partId.size(); ++i) r[2 + i / 2] |= uint16_t(uint8_t(c.partId[i]) << (i % 2 ? 0 : 8));
  r[100] = uint16_t((s.ready ? 1 : 0) | (s.busy ? 2 : 0) | (s.done ? 4 : 0) | (s.pass ? 8 : 0) | (s.fail ? 16 : 0) |
                    (s.error ? 32 : 0) | (s.online ? 64 : 0));
  r[101] = uint16_t(s.errorCode);
  r[102] = uint16_t(s.activeJob);
  r[103] = uint16_t(s.triggerCount >> 16);
  r[104] = uint16_t(s.triggerCount & 0xffff);
  r[105] = uint16_t(s.resultCount);
  for (int i = 0; i < kPlcResultSlots; ++i) {
    float f = float(s.results[i]);
    uint32_t u;
    std::memcpy(&u, &f, 4);
    r[110 + 2 * i] = uint16_t(u >> 16);
    r[111 + 2 * i] = uint16_t(u & 0xffff);
  }
  return r;
}

std::vector<uint8_t> ModbusTcpServer::handlePdu(const std::vector<uint8_t>& pdu) {
  if (pdu.empty()) return exception(0, 1);
  uint8_t fc = pdu[0];
  auto regs = snapshot();
  auto writeControlRegs = [&](const std::vector<uint16_t>& r) {
    PlcControl c;
    c.trigger = r[0] & 1;
    c.resultAck = r[0] & 2;
    c.clearError = r[0] & 4;
    c.jobNumber = r[1];
    for (int i = 0; i < 16; ++i) {
      char ch = char((r[2 + i / 2] >> (i % 2 ? 0 : 8)) & 0xff);
      if (!ch) break;
      c.partId += ch;
    }
    table_.writeControl(c, "modbus");
  };
  switch (fc) {
    case 0x03:
    case 0x04: {
      if (pdu.size() < 5) return exception(fc, 3);
      uint16_t a = be16(&pdu[1]), n = be16(&pdu[3]);
      if (n < 1 || n > 125) return exception(fc, 3);
      if (a + n > kRegs) return exception(fc, 2);
      std::vector<uint8_t> out{fc, uint8_t(2 * n)};
      for (int i = 0; i < n; ++i) put16(out, regs[a + i]);
      return out;
    }
    case 0x06: {
      if (pdu.size() < 5) return exception(fc, 3);
      uint16_t a = be16(&pdu[1]), v = be16(&pdu[3]);
      if (a > 9) return exception(fc, 2);
      regs[a] = v;
      writeControlRegs(regs);
      return pdu;
    }
    case 0x10: {
      if (pdu.size() < 6) return exception(fc, 3);
      uint16_t a = be16(&pdu[1]), n = be16(&pdu[3]);
      uint8_t bytes = pdu[5];
      if (n < 1 || n > 123 || bytes != 2 * n || pdu.size() < size_t(6 + bytes)) return exception(fc, 3);
      if (a + n > 10) return exception(fc, 2);
      for (int i = 0; i < n; ++i) regs[a + i] = be16(&pdu[6 + 2 * i]);
      writeControlRegs(regs);
      std::vector<uint8_t> out{fc};
      put16(out, a);
      put16(out, n);
      return out;
    }
    case 0x01:
    case 0x02: {
      if (pdu.size() < 5) return exception(fc, 3);
      uint16_t a = be16(&pdu[1]), n = be16(&pdu[3]);
      uint16_t word = fc == 0x01 ? regs[0] : regs[100];
      int maxBits = fc == 0x01 ? 3 : 7;
      if (n < 1 || n > 2000) return exception(fc, 3);
      if (a + n > maxBits) return exception(fc, 2);
      std::vector<uint8_t> out{fc, uint8_t((n + 7) / 8)};
      out.resize(2 + (n + 7) / 8, 0);
      for (int i = 0; i < n; ++i)
        if (word & (1 << (a + i))) out[2 + i / 8] |= uint8_t(1 << (i % 8));
      return out;
    }
    case 0x05: {
      if (pdu.size() < 5) return exception(fc, 3);
      uint16_t a = be16(&pdu[1]), v = be16(&pdu[3]);
      if (a > 2) return exception(fc, 2);
      if (v != 0xFF00 && v != 0) return exception(fc, 3);
      if (v) regs[0] |= uint16_t(1 << a); else regs[0] &= uint16_t(~(1 << a));
      writeControlRegs(regs);
      return pdu;
    }
    case 0x0F: {
      if (pdu.size() < 6) return exception(fc, 3);
      uint16_t a = be16(&pdu[1]), n = be16(&pdu[3]);
      uint8_t bytes = pdu[5];
      if (n < 1 || bytes != (n + 7) / 8 || pdu.size() < size_t(6 + bytes)) return exception(fc, 3);
      if (a + n > 3) return exception(fc, 2);
      for (int i = 0; i < n; ++i) {
        bool b = pdu[6 + i / 8] & (1 << (i % 8));
        if (b) regs[0] |= uint16_t(1 << (a + i)); else regs[0] &= uint16_t(~(1 << (a + i)));
      }
      writeControlRegs(regs);
      std::vector<uint8_t> out{fc};
      put16(out, a);
      put16(out, n);
      return out;
    }
    default:
      return exception(fc, 1);
  }
}

void ModbusTcpServer::start(int port, const std::string& bindAddress) {
  stop();
  auto s = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
  if (s == SKV_INVALID) throw std::runtime_error("modbus: cannot create socket");
  int one = 1;
  setsockopt(s, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char*>(&one), sizeof(one));
  sockaddr_in addr{};
  addr.sin_family = AF_INET;
  addr.sin_port = htons(uint16_t(port));
  inet_pton(AF_INET, bindAddress.c_str(), &addr.sin_addr);
  if (::bind(s, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0 || ::listen(s, 8) != 0) {
    SKV_CLOSE(s);
    throw std::runtime_error("modbus: cannot listen on port " + std::to_string(port) +
                             " (port 502 needs administrator/root rights on some systems)");
  }
  socklen_t len = sizeof(addr);
  getsockname(s, reinterpret_cast<sockaddr*>(&addr), &len);
  port_ = ntohs(addr.sin_port);
  listen_ = intptr_t(s);
  running_ = true;
  acceptThread_ = std::thread([this] { acceptLoop(); });
}

void ModbusTcpServer::stop() {
  if (!running_) return;
  running_ = false;
#ifdef _WIN32
  ::shutdown(SOCKET(listen_), SD_BOTH);
#else
  ::shutdown(int(listen_), SHUT_RDWR);
#endif
  SKV_CLOSE(sock_t(listen_));
  if (acceptThread_.joinable()) acceptThread_.join();
  std::lock_guard<std::mutex> l(clientsMu_);
  for (auto c : clientSocks_) {
#ifdef _WIN32
    ::shutdown(SOCKET(c), SD_BOTH);
#else
    ::shutdown(int(c), SHUT_RDWR);
#endif
  }
  for (auto& t : clients_)
    if (t.joinable()) t.join();
  clients_.clear();
  clientSocks_.clear();
}

void ModbusTcpServer::acceptLoop() {
  while (running_) {
    auto c = ::accept(sock_t(listen_), nullptr, nullptr);
    if (c == SKV_INVALID || !running_) {
      if (c != SKV_INVALID) SKV_CLOSE(c);
      if (!running_) break;
      continue;
    }
    int one = 1;
    setsockopt(c, IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char*>(&one), sizeof(one));
    std::lock_guard<std::mutex> l(clientsMu_);
    clientSocks_.push_back(intptr_t(c));
    clients_.emplace_back([this, c] { clientLoop(intptr_t(c)); });
  }
}

void ModbusTcpServer::clientLoop(intptr_t s) {
  auto sock = sock_t(s);
  uint8_t hdr[7];
  while (running_ && recvAll(s, hdr, 7)) {
    uint16_t len = be16(&hdr[4]);
    if (len < 2 || len > 260) break;
    std::vector<uint8_t> pdu(len - 1);
    if (!recvAll(s, pdu.data(), pdu.size())) break;
    auto resp = (be16(&hdr[2]) == 0) ? handlePdu(pdu) : exception(pdu.empty() ? 0 : pdu[0], 1);
    std::vector<uint8_t> out(hdr, hdr + 7);
    uint16_t rl = uint16_t(resp.size() + 1);
    out[4] = uint8_t(rl >> 8);
    out[5] = uint8_t(rl & 0xff);
    out.insert(out.end(), resp.begin(), resp.end());
    if (::send(sock, reinterpret_cast<const char*>(out.data()), int(out.size()), 0) != int(out.size())) break;
  }
  SKV_CLOSE(sock);
}

}  // namespace skv::rt
