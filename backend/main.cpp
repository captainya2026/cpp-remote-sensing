#ifdef __INTELLISENSE__
#pragma hdrstop
#endif
#include "core/runtime.hpp"
#include "core/performance.hpp"
#include <cstdlib>
#include "api/routes.hpp"
#include <httplib.h>
#include <iostream>

void register_desktop(httplib::Server&);
void register_analysis(httplib::Server&);
void register_experiments(httplib::Server&);

int wmain(int argc,wchar_t** argv) {
    app::initialize(argv[0]);
    analysis::performance(); // Outlive the worker pool during shutdown.
    if(app::portable)std::filesystem::current_path(app::root);
    auto web=app::portable?std::string("web"):(app::root/"web").u8string();
    constexpr char host[] = "127.0.0.1";
    const int port = std::getenv("REMOTE_TEST_PORT") ? 18080 : (app::portable?18088:8080);

    httplib::Server server;


    if (!server.set_mount_point("/", web)) {
        std::cerr << "Could not open web directory: " << web << '\n';
        return 1;
    }

    // Keep version A URLs stable after grouping static files by purpose.
    if (!app::portable) {
        for (const auto* folder : {"pages/data", "pages/studio", "pages/cases", "pages/results", "css", "js", "templates"}) {
            if (!server.set_mount_point("/", web + "/" + folder)) {
                std::cerr << "Missing web directory: " << folder << std::endl;
                return 1;
            }
        }
    }

    if (!server.bind_to_port(host, port)) {
        std::cerr << "Could not bind to " << host << ':' << port << '\n';
        return 1;
    }

    try {
        register_routes(server);
        register_experiments(server);
        register_analysis(server);
        register_desktop(server);
    } catch (const std::exception& error) {
        std::cerr << "Could not initialize backend: " << error.what() << '\n';
        return 1;
    }

    if(app::portable&& !std::getenv("REMOTE_TEST_PORT")&&!std::getenv("REMOTE_HEADLESS"))
        std::system("start http://127.0.0.1:18088/native.html");
    std::cout << "Backend running at http://" << host << ':' << port
              << "/" << std::endl;
    return server.listen_after_bind() ? 0 : 1;
}
