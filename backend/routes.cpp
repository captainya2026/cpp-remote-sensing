#include "routes.hpp"
#include <httplib.h>

void register_routes(httplib::Server& server) {
    server.Get("/api/health", [](const httplib::Request&, httplib::Response& response) {
        response.set_content(R"({"status":"ok"})", "application/json");
    });
}
