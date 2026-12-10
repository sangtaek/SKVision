// SKVision runtime: Modbus TCP server (slave) exposing the PLC handshake.
//
// Holding registers (function 3 / 6 / 16; input registers via function 4 read the same map):
//   0        Control word  bit0 Trigger, bit1 ResultAck, bit2 ClearError        (PLC writes)
//   1        Job number                                                         (PLC writes)
//   2..9     Part id, 16 ASCII chars, 2 per register, high byte first           (PLC writes)
//   100      Status word   bit0 Ready, bit1 Busy, bit2 Done, bit3 Pass, bit4 Fail, bit5 Error, bit6 Online
//   101      Error code
//   102      Active job number
//   103,104  Trigger count (uint32, high word first)
//   105      Result count
//   110..173 Results 0..31 as IEEE-754 float32, high word first
// Coils 0..2 mirror the control bits; discrete inputs 0..6 mirror the status bits.
#pragma once
#include <atomic>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include "skv/runtime/plc.hpp"

namespace skv::rt {

class ModbusTcpServer {
 public:
  explicit ModbusTcpServer(PlcTable& table) : table_(table) {}
  ~ModbusTcpServer() { stop(); }
  void start(int port, const std::string& bindAddress = "0.0.0.0");  // throws on bind failure
  void stop();
  int port() const { return port_; }
  bool running() const { return running_; }

  // Exposed for tests: processes one request PDU (function code + data) and returns the response PDU.
  std::vector<uint8_t> handlePdu(const std::vector<uint8_t>& pdu);

 private:
  void acceptLoop();
  void clientLoop(intptr_t sock);
  std::vector<uint16_t> snapshot() const;
  PlcTable& table_;
  std::atomic<bool> running_{false};
  intptr_t listen_ = -1;
  int port_ = 0;
  std::thread acceptThread_;
  std::mutex clientsMu_;
  std::vector<std::thread> clients_;
  std::vector<intptr_t> clientSocks_;
};

}  // namespace skv::rt
