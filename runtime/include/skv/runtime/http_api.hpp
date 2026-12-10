// SKVision runtime: REST + Server-Sent Events API and static hosting of the web designer.
#pragma once
#include <memory>
#include <string>

#include "skv/runtime/station.hpp"

namespace skv::rt {

struct HttpOptions {
  std::string host = "127.0.0.1";
  int port = 8080;
  std::string webRoot;   // folder with the designer's index.html ("" = API only)
  std::string token;     // if set, API calls need "Authorization: Bearer <token>" or ?token=
  std::string jobsDir = "jobs";
};

class HttpApi {
 public:
  HttpApi(Station& station, HttpOptions opt);
  ~HttpApi();
  // Blocks until stop() is called. Throws if the port cannot be bound.
  void run();
  void stop();
  int boundPort() const;

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

}  // namespace skv::rt
