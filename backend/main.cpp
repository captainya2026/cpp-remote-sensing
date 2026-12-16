#include <cstdlib>
#include "routes.hpp"
#include <httplib.h>
#include <iostream>

void register_analysis(httplib::Server&);
void register_experiments(httplib::Server&);

int main() {
    constexpr char host[] = "127.0.0.1";
    const int port = std::getenv("REMOTE_TEST_PORT") ? 18080 : 8080;

    httplib::Server server;


    if (!server.set_mount_point("/", REMOTE_WEB_DIR)) {
        std::cerr << "Could not open web directory: " << REMOTE_WEB_DIR << '\n';
        return 1;
    }

    if (!server.bind_to_port(host, port)) {
        std::cerr << "Could not bind to " << host << ':' << port << '\n';
        return 1;
    }

    try {
        register_routes(server);
        register_experiments(server);
        register_analysis(server);
    } catch (const std::exception& error) {
        std::cerr << "Could not initialize backend: " << error.what() << '\n';
        return 1;
    }

    std::cout << "Backend running at http://" << host << ':' << port
              << "/" << std::endl;
    return server.listen_after_bind() ? 0 : 1;
}
