cmake_minimum_required(VERSION 3.16)
project(RemoteSensingPlatform LANGUAGES CXX)

add_executable(remote_backend
    backend/engine/mask_analysis.cpp
    backend/main.cpp
    backend/services/experiments.cpp
    backend/api/routes.cpp
    backend/database/catalog.cpp
)
target_compile_features(remote_backend PRIVATE cxx_std_17)
target_compile_definitions(remote_backend PRIVATE
    REMOTE_DATA_DIR="${CMAKE_CURRENT_SOURCE_DIR}/data"
    REMOTE_EUROSAT_MODEL="${CMAKE_CURRENT_SOURCE_DIR}/models/eurosat-resnet50-opencv.onnx"
    REMOTE_FLAIR_MODEL="${CMAKE_CURRENT_SOURCE_DIR}/models/flair_12cl_resnet34_unet.onnx"
    REMOTE_BUILDING_MODEL="${CMAKE_CURRENT_SOURCE_DIR}/models/panoptes-buildings-v1.onnx"
    REMOTE_WEB_DIR="${CMAKE_CURRENT_SOURCE_DIR}/web"
)
set_target_properties(remote_backend PROPERTIES CXX_EXTENSIONS OFF)
target_include_directories(remote_backend SYSTEM PRIVATE third_party/cpp-httplib)
if(MSVC)
    target_compile_options(remote_backend PRIVATE /EHsc /utf-8 /bigobj)
endif()
if(WIN32)
    target_link_libraries(remote_backend PRIVATE ws2_32 winsqlite3)
endif()

# Use the local Windows installation as a hint. Other machines can set OpenCV_DIR.
if(WIN32)
    find_package(OpenCV REQUIRED COMPONENTS core imgcodecs imgproc dnn HINTS "C:/opencv/build")
else()
    find_package(OpenCV REQUIRED COMPONENTS core imgcodecs imgproc dnn)
endif()
target_link_libraries(remote_backend PRIVATE opencv_core opencv_imgcodecs opencv_imgproc opencv_dnn)

if(WIN32 AND TARGET opencv_world)
    add_custom_command(TARGET remote_backend POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "$<TARGET_FILE:opencv_world>" "$<TARGET_FILE_DIR:remote_backend>"
        VERBATIM
    )
endif()

include(CTest)
if(BUILD_TESTING)
    add_executable(survey_test tests/cpp/survey_test.cpp)
    add_executable(experiments_test tests/cpp/experiments_test.cpp)
    target_compile_features(experiments_test PRIVATE cxx_std_17)
    target_link_libraries(experiments_test PRIVATE opencv_core opencv_imgproc)
    if(MSVC)
        target_compile_options(experiments_test PRIVATE /utf-8)
    endif()
    add_test(NAME parallel_and_graph COMMAND experiments_test)
    target_compile_features(survey_test PRIVATE cxx_std_17)
    target_link_libraries(survey_test PRIVATE opencv_core opencv_imgproc)
    if(MSVC)
        target_compile_options(survey_test PRIVATE /utf-8)
    endif()
    add_test(NAME survey_algorithms COMMAND survey_test)
endif()
# Pinned header-only dependencies; the matching native runtimes come from the GIS environment.
function(verified_header name url sha)
    set(dst "${CMAKE_BINARY_DIR}/${name}")
    if(NOT EXISTS "${dst}")
        file(DOWNLOAD "${url}" "${dst}" EXPECTED_HASH "SHA256=${sha}" TLS_VERIFY ON)
    endif()
    file(SHA256 "${dst}" actual)
    if(NOT actual STREQUAL sha)
        message(FATAL_ERROR "Invalid dependency: ${name}")
    endif()
endfunction()
verified_header(json.hpp https://raw.githubusercontent.com/nlohmann/json/v3.11.3/single_include/nlohmann/json.hpp 9bea4c8066ef4a1c206b2be5a36302f8926f7fdc6087af5d20b417d0cf103ea6)
verified_header(onnxruntime_c_api.h https://raw.githubusercontent.com/microsoft/onnxruntime/v1.19.2/include/onnxruntime/core/session/onnxruntime_c_api.h f4047359e0dbf2078fff0e88bfb806de3c2b8891a895ac0dffdc3dfcb8bb489b)
target_include_directories(remote_backend SYSTEM PRIVATE "${CMAKE_BINARY_DIR}")
set(GIS_PACKAGES "${CMAKE_SOURCE_DIR}/build/gis-env/Lib/site-packages" CACHE PATH "Native GIS dependencies")
target_compile_definitions(remote_backend PRIVATE GIS_PACKAGES="${GIS_PACKAGES}" MODEL_DIR="${CMAKE_SOURCE_DIR}/models")
target_link_libraries(remote_backend PRIVATE winhttp)
target_sources(remote_backend PRIVATE backend/engine/image_engine.cpp backend/engine/analysis_strategy.cpp backend/gis/geodata.cpp backend/services/analysis_service.cpp backend/api/desktop.cpp)

target_sources(remote_backend PRIVATE backend/services/reports.cpp backend/services/tools.cpp)
if(BUILD_TESTING)
    add_executable(evaluation_test tests/cpp/evaluation_test.cpp)
    target_include_directories(evaluation_test PRIVATE "${CMAKE_BINARY_DIR}")
    target_compile_definitions(evaluation_test PRIVATE REMOTE_WEB_DIR="${CMAKE_SOURCE_DIR}/web" GIS_PACKAGES="." MODEL_DIR=".")
    target_compile_features(evaluation_test PRIVATE cxx_std_17)
    target_link_libraries(evaluation_test PRIVATE opencv_core opencv_imgproc)
    if(MSVC)
        target_compile_options(evaluation_test PRIVATE /utf-8)
    endif()
    add_test(NAME spatial_and_metrics COMMAND evaluation_test)
endif()
