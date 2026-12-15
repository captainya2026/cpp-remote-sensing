cmake_minimum_required(VERSION 3.16)
project(RemoteSensingPlatform LANGUAGES CXX)

add_executable(remote_backend
    backend/mask_analysis.cpp
    backend/main.cpp
    backend/experiments.cpp
    backend/workbench.cpp
    backend/routes.cpp
    backend/catalog.cpp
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
    add_executable(survey_test tests/survey_test.cpp)
    add_executable(experiments_test tests/experiments_test.cpp)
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
