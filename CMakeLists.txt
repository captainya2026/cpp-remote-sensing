cmake_minimum_required(VERSION 3.16)
project(RemoteSensingPlatform LANGUAGES CXX)

add_executable(remote_backend
    backend/main.cpp
    backend/routes.cpp
)
target_compile_features(remote_backend PRIVATE cxx_std_17)
target_compile_definitions(remote_backend PRIVATE
    REMOTE_WEB_DIR="${CMAKE_CURRENT_SOURCE_DIR}/web"
)
set_target_properties(remote_backend PROPERTIES CXX_EXTENSIONS OFF)
target_include_directories(remote_backend SYSTEM PRIVATE third_party/cpp-httplib)
if(MSVC)
    target_compile_options(remote_backend PRIVATE /EHsc)
endif()
if(WIN32)
    target_link_libraries(remote_backend PRIVATE ws2_32)
endif()
