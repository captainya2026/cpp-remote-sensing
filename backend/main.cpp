#include "routes.hpp"
#include <httplib.h>
#include <iostream>

int main() {
    constexpr char host[] = "127.0.0.1";
    constexpr int port = 8080;

    httplib::Server server;
    register_routes(server);

    if (!server.set_mount_point("/", REMOTE_WEB_DIR)) {
        std::cerr << "Could not open web directory: " << REMOTE_WEB_DIR << '\n';
        return 1;
    }

    if (!server.bind_to_port(host, port)) {
        std::cerr << "Could not bind to " << host << ':' << port << '\n';
        return 1;
    }

    std::cout << "Backend running at http://" << host << ':' << port
              << "/" << std::endl;
    return server.listen_after_bind() ? 0 : 1;
}
