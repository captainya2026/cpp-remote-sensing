#pragma once

#include <httplib.h>

void register_catalog_routes(httplib::Server& server,
                             httplib::Server::Handler analyze_image);
