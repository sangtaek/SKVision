#include "skv/runtime/http_api.hpp"

#include <httplib.h>

#include <condition_variable>
#include <deque>
#include <filesystem>
#include <regex>

#include "skv/io.hpp"
#include "skv/runtime/opcua_server.hpp"

namespace skv::rt {
namespace fs = std::filesystem;

struct HttpApi::Impl {
  Station& st;
  HttpOptions opt;
  httplib::Server svr;
  int port = 0;
  Impl(Station& s, HttpOptions o) : st(s), opt(std::move(o)) {}

  static void sendJson(httplib::Response& res, const json& j, int status = 200) {
    res.status = status;
    res.set_content(j.dump(), "application/json");
  }
  static void sendError(httplib::Response& res, const std::string& msg, int status = 400) {
    sendJson(res, {{"error", msg}}, status);
  }
  static json body(const httplib::Request& req) {
    if (req.body.empty()) return json::object();
    return json::parse(req.body);
  }
  std::string jobFile(const std::string& name) {
    static const std::regex ok("^[A-Za-z0-9_. -]+\\.json$");
    if (!std::regex_match(name, ok)) throw std::runtime_error("job file names must be plain names ending in .json");
    return (fs::path(opt.jobsDir) / name).string();
  }

  // Wraps a handler with auth and error handling.
  httplib::Server::Handler h(std::function<void(const httplib::Request&, httplib::Response&)> f) {
    return [this, f](const httplib::Request& req, httplib::Response& res) {
      if (!opt.token.empty()) {
        std::string auth = req.get_header_value("Authorization");
        std::string q = req.has_param("token") ? req.get_param_value("token") : "";
        if (auth != "Bearer " + opt.token && q != opt.token) return sendError(res, "unauthorized", 401);
      }
      try {
        f(req, res);
      } catch (const json::exception& e) {
        sendError(res, std::string("bad JSON: ") + e.what());
      } catch (const std::exception& e) {
        sendError(res, e.what());
      }
    };
  }

  void routes() {
    svr.Get("/api/info", h([](auto&, auto& res) {
      sendJson(res, {{"product", "SKVision"}, {"version", "0.1.0"}, {"cameraTypes", availableCameraTypes()},
                     {"opcua", OpcUaServer::available()}});
    }));
    svr.Get("/api/status", h([this](auto&, auto& res) { sendJson(res, st.status()); }));
    svr.Post("/api/online", h([this](auto& req, auto& res) {
      st.setOnline(body(req).value("online", true));
      sendJson(res, st.status());
    }));

    // ---- tools & jobs
    svr.Get("/api/tools", h([](auto&, auto& res) {
      json a = json::array();
      for (auto* t : ToolRegistry::instance().all()) a.push_back(toJson(t->desc()));
      sendJson(res, a);
    }));
    svr.Get("/api/job", h([this](auto&, auto& res) { sendJson(res, st.job()); }));
    svr.Put("/api/job", h([this](auto& req, auto& res) {
      json j = body(req);
      auto errs = validateJob(j);
      if (!errs.empty()) return sendJson(res, {{"error", "invalid job"}, {"problems", errs}}, 400);
      st.setJob(j);
      sendJson(res, {{"ok", true}});
    }));
    svr.Post("/api/job/validate", h([this](auto& req, auto& res) { sendJson(res, {{"problems", validateJob(body(req))}}); }));
    svr.Get("/api/jobs", h([this](auto&, auto& res) { sendJson(res, st.listJobs()); }));
    svr.Post("/api/job/save", h([this](auto& req, auto& res) {
      st.saveJob(jobFile(body(req).at("file").template get<std::string>()));
      sendJson(res, {{"ok", true}});
    }));
    svr.Post("/api/job/load", h([this](auto& req, auto& res) {
      st.loadJob(jobFile(body(req).at("file").template get<std::string>()));
      sendJson(res, st.job());
    }));
    svr.Post("/api/model/train", h([this](auto& req, auto& res) {
      json b = body(req);
      Value roi = fromJson(b.at("roi"));
      sendJson(res, st.trainShapeModel(b.value("name", "part"), toRect(roi), b.value("params", json::object())));
    }));

    // ---- inspection
    svr.Post("/api/trigger", h([this](auto& req, auto& res) {
      st.trigger(body(req).value("partId", ""));
      sendJson(res, {{"ok", true}}, 202);
    }));
    svr.Post("/api/run", h([this](auto&, auto& res) {
      auto r = st.rerun();
      if (!r) return sendError(res, "no image yet: trigger the camera or upload an image");
      sendJson(res, st.lastResult());
    }));
    svr.Post("/api/image", h([this](auto& req, auto& res) {
      std::vector<uint8_t> bytes(req.body.begin(), req.body.end());
      ImageU8 img = decodeImage(bytes);
      if (req.has_param("run") && req.get_param_value("run") == "0") {
        st.setLastImage(img);
        return sendJson(res, {{"width", img.width()}, {"height", img.height()}});
      }
      st.inspect(img, "upload");
      sendJson(res, st.lastResult());
    }));
    svr.Get("/api/image/last.png", h([this](auto&, auto& res) {
      auto img = st.lastImage();
      if (!img) return sendError(res, "no image", 404);
      auto png = encodePng(*img);
      res.set_header("Cache-Control", "no-store");
      res.set_content(std::string(png.begin(), png.end()), "image/png");
    }));
    svr.Get(R"(/api/image/(\d+)\.png)", h([this](auto& req, auto& res) {
      auto img = st.historyImage(std::stoll(req.matches[1]));
      if (!img) return sendError(res, "image no longer in history", 404);
      auto png = encodePng(*img);
      res.set_content(std::string(png.begin(), png.end()), "image/png");
    }));
    svr.Get("/api/result/last", h([this](auto&, auto& res) { sendJson(res, st.lastResult()); }));
    svr.Get("/api/history", h([this](auto&, auto& res) { sendJson(res, st.history()); }));

    // ---- camera & PLC
    svr.Get("/api/camera", h([this](auto&, auto& res) { sendJson(res, st.cameraConfig().toJson()); }));
    svr.Put("/api/camera", h([this](auto& req, auto& res) {
      json merged = st.cameraConfig().toJson();
      merged.update(body(req));
      st.configureCamera(CameraConfig::fromJson(merged));
      sendJson(res, merged);
    }));
    svr.Get("/api/plc", h([this](auto&, auto& res) { sendJson(res, st.plc().toJson()); }));
    svr.Post("/api/plc/control", h([this](auto& req, auto& res) {
      // Lets the designer act as a PLC for commissioning: writes the control signals.
      json b = body(req);
      PlcControl c = st.plc().control();
      c.trigger = b.value("trigger", c.trigger);
      c.resultAck = b.value("resultAck", c.resultAck);
      c.clearError = b.value("clearError", c.clearError);
      c.jobNumber = b.value("jobNumber", c.jobNumber);
      c.partId = b.value("partId", c.partId);
      st.plc().writeControl(c, "http");
      sendJson(res, st.plc().toJson());
    }));

    // ---- live events (Server-Sent Events)
    svr.Get("/api/events", h([this](auto&, auto& res) {
      struct Q {
        std::mutex mu;
        std::condition_variable cv;
        std::deque<std::string> items;
        bool closed = false;
      };
      auto q = std::make_shared<Q>();
      int id = st.subscribe([q](const std::string& ev, const json& data) {
        std::lock_guard<std::mutex> l(q->mu);
        if (q->items.size() > 50) q->items.pop_front();  // slow client: drop the oldest
        q->items.push_back("event: " + ev + "\ndata: " + data.dump() + "\n\n");
        q->cv.notify_all();
      });
      res.set_header("Cache-Control", "no-store");
      res.set_chunked_content_provider(
          "text/event-stream",
          [q](size_t, httplib::DataSink& sink) {
            std::unique_lock<std::mutex> l(q->mu);
            q->cv.wait_for(l, std::chrono::seconds(10), [&] { return !q->items.empty() || q->closed; });
            if (q->closed) return false;
            if (q->items.empty()) {
              static const std::string ka = ": keep-alive\n\n";
              l.unlock();
              return sink.write(ka.data(), ka.size());
            }
            std::string s = std::move(q->items.front());
            q->items.pop_front();
            l.unlock();
            return sink.write(s.data(), s.size());
          },
          [this, id, q](bool) {
            st.unsubscribe(id);
            std::lock_guard<std::mutex> l(q->mu);
            q->closed = true;
          });
    }));

    if (!opt.webRoot.empty()) svr.set_mount_point("/", opt.webRoot);
    svr.set_payload_max_length(64ull << 20);
  }
};

HttpApi::HttpApi(Station& station, HttpOptions opt) : impl_(std::make_unique<Impl>(station, std::move(opt))) { impl_->routes(); }
HttpApi::~HttpApi() { stop(); }

void HttpApi::run() {
  auto& d = *impl_;
  d.port = d.opt.port == 0 ? d.svr.bind_to_any_port(d.opt.host) : (d.svr.bind_to_port(d.opt.host, d.opt.port) ? d.opt.port : -1);
  if (d.port <= 0) throw std::runtime_error("http: cannot listen on " + d.opt.host + ":" + std::to_string(d.opt.port));
  d.svr.listen_after_bind();
}

void HttpApi::stop() { impl_->svr.stop(); }
int HttpApi::boundPort() const { return impl_->port; }

}  // namespace skv::rt
