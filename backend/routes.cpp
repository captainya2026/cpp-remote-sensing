#ifdef __INTELLISENSE__
#pragma hdrstop
#endif

#include "routes.hpp"
#include "mask_analysis.hpp"
#include "catalog.hpp"
#include <httplib.h>
#include <array>
#include <chrono>
#include <thread>
#include <charconv>
#include <opencv2/dnn.hpp>
#include <opencv2/imgcodecs.hpp>
#include <opencv2/imgproc.hpp>
#include <algorithm>
#include <cmath>
#include <iostream>
#include <mutex>
#include <string>
#include <vector>

// Overlap adjacent tiles by using a context margin, and retain each central region once.
template<class Predict>
cv::Mat tiled_classes(const cv::Mat& image, Predict predict) {
    constexpr int tile = 512;
    constexpr int margin = 32;
    constexpr int stride = tile - 2 * margin;
    if (image.size() == cv::Size(tile,tile)) return predict(image);
    cv::Mat padded, result(image.size(), CV_8U);
    cv::copyMakeBorder(image, padded, margin, tile, margin, tile, cv::BORDER_REPLICATE);
    for (int y=0; y<image.rows; y+=stride) {
        for (int x=0; x<image.cols; x+=stride) {
            cv::Rect dest(x,y,std::min(stride,image.cols-x),std::min(stride,image.rows-y));
            auto classes = predict(padded(cv::Rect(x,y,tile,tile)));
            classes(cv::Rect(margin,margin,dest.width,dest.height)).copyTo(result(dest));
        }
    }
    return result;
}

void register_routes(httplib::Server& server) {
    server.Get("/api/health", [](const httplib::Request&, httplib::Response& response) {
        response.set_content(R"({"status":"ok"})", "application/json");
    });

    static constexpr std::size_t max_image_bytes = 10 * 1024 * 1024;
    server.set_payload_max_length(max_image_bytes + 64 * 1024);

    const auto handle_image = [](const httplib::Request& request, httplib::Response& response) {
        if (!request.is_multipart_form_data() || !request.form.has_file("image")) {
            response.status = 400;
            response.set_content(R"({"error":"Choose an image to upload."})", "application/json");
            return;
        }

        const auto file = request.form.get_file("image");
        if (file.content.size() > max_image_bytes) {
            response.status = 413;
            response.set_content(R"({"error":"Image exceeds 10 MB."})", "application/json");
            return;
        }

        const bool buildings = request.path == "/api/images/buildings";
        const bool binary = buildings || request.path == "/api/images/threshold";
        const bool edges = request.path == "/api/images/edges";
        const bool land_cover = request.path == "/api/images/land-cover";
        const bool histogram = request.path == "/api/images/histogram";
        const bool grayscale = binary || edges || histogram || request.path == "/api/images/grayscale";
        int min_region = 1;
        if (binary && request.has_param("min_region")) {
            const auto value = request.get_param_value("min_region");
            const auto end = value.data() + value.size();
            const auto parsed = std::from_chars(value.data(), end, min_region);
            if (parsed.ec != std::errc{} || parsed.ptr != end || min_region < 1 || min_region > 1000000) {
                response.status = 400;
                response.set_content(R"({"error":"Minimum region size must be 1 to 1000000 pixels."})",
                                     "application/json");
                return;
            }
        }
        const bool automatic = binary && request.get_param_value("threshold") == "auto";
        int threshold = 0;
        if (binary && !automatic && !buildings) {
            const auto value = request.get_param_value("threshold");
            const auto end = value.data() + value.size();
            const auto parsed = std::from_chars(value.data(), end, threshold);
            if (parsed.ec != std::errc{} || parsed.ptr != end || threshold < 0 || threshold > 255) {
                response.status = 400;
                response.set_content(R"({"error":"Threshold must be an integer from 0 to 255."})",
                                     "application/json");
                return;
            }
        }
        const int mode = grayscale && !buildings ? cv::IMREAD_GRAYSCALE : cv::IMREAD_COLOR;
        cv::Mat image;
        try {
            const std::vector<unsigned char> bytes(file.content.begin(), file.content.end());
            image = cv::imdecode(bytes, mode | cv::IMREAD_IGNORE_ORIENTATION);
        } catch (const cv::Exception&) {
            // Oversized or malformed images can make the decoder throw.
        }

        if (image.empty()) {
            response.status = 422;
            response.set_content(R"({"error":"Unable to decode this image."})", "application/json");
            return;
        }

        if (request.path == "/api/images/exg-benchmark") {
            using Clock = std::chrono::steady_clock;
            cv::Mat serial(image.size(),CV_16S),parallel(image.size(),CV_16S);
            auto calculate = [&](cv::Mat& out, int first, int end) {
                for(int y=first;y<end;++y) {
                    const auto* row=image.ptr<cv::Vec3b>(y);
                    auto* target=out.ptr<short>(y);
                    for(int x=0;x<image.cols;++x)
                        target[x]=2*row[x][1]-row[x][0]-row[x][2];
                }
            };
            auto start=Clock::now();
            calculate(serial,0,image.rows);
            auto split=Clock::now();
            unsigned count=std::min(4,image.rows);
            std::vector<std::thread> workers;
            try {
                for(unsigned i=0;i<count;++i)
                    workers.emplace_back(calculate,std::ref(parallel),int(i*image.rows/count),int((i+1)*image.rows/count));
            } catch (...) {
                for(auto& w:workers) w.join();
                throw;
            }
            for(auto& w:workers) w.join();
            auto end=Clock::now();
            auto ms=[](auto d){return std::chrono::duration<double,std::milli>(d).count();};
            std::string body="{\"serial_ms\":"+std::to_string(ms(split-start))+
                ",\"parallel_ms\":"+std::to_string(ms(end-split))+
                ",\"threads\":"+std::to_string(count)+",\"identical\":"+
                (cv::countNonZero(serial!=parallel)==0?"true":"false")+"}";
            response.set_content(body,"application/json");
            return;
        }
        if (request.path == "/api/images/flair") {
            try {
                auto result = tiled_classes(image, [&](const cv::Mat& tile) {
                cv::Mat input = cv::dnn::blobFromImage(tile, 1, tile.size(),
                    cv::Scalar(105.08, 110.87, 101.82), true);
                const float deviation[] = {52.17f, 45.38f, 44.00f};
                for (int c = 0; c < 3; ++c) {
                    cv::Mat plane(tile.size(), CV_32F, input.ptr<float>(0, c));
                    plane /= deviation[c];
                }
                cv::Mat scores;
                {
                    static std::mutex mutex;
                    std::lock_guard<std::mutex> lock(mutex);
                    static auto net = cv::dnn::readNetFromONNX(REMOTE_FLAIR_MODEL);
                    net.setInput(input);
                    scores = net.forward().clone();
                }
                if (scores.dims != 4 || scores.size[0] != 1 || scores.size[1] < 12 ||
                    scores.size[2] != 512 || scores.size[3] != 512 || scores.type() != CV_32F)
                    throw std::runtime_error("Unexpected FLAIR output.");
                cv::Mat classes(tile.size(), CV_8U, cv::Scalar(0));
                cv::Mat best(tile.size(), CV_32F, scores.ptr<float>(0, 0));
                for (int c = 1; c < 12; ++c) {
                    cv::Mat plane(tile.size(), CV_32F, scores.ptr<float>(0, c));
                    cv::Mat higher = plane > best;
                    classes.setTo(c, higher);
                    plane.copyTo(best, higher);
                }
                return classes;
                });
                std::vector<uchar> png;
                cv::imencode(".png", result, png);
                response.set_content(reinterpret_cast<const char*>(png.data()), png.size(), "image/png");
            } catch (const std::exception& error) {
                std::cerr << "FLAIR: " << error.what() << std::endl;
                response.status = 503;
                response.set_content("FLAIR model unavailable.", "text/plain");
            }
            return;
        }
        if (land_cover) {
            if (image.size() != cv::Size(64, 64)) {
                response.status = 422;
                response.set_content(R"({"error":"EuroSAT requires a 64 x 64 RGB satellite tile."})", "application/json");
                return;
            }
            try {
                cv::Mat resized;
                cv::resize(image, resized, {232, 232}, 0, 0, cv::INTER_CUBIC);
                auto input = cv::dnn::blobFromImage(resized(cv::Rect(4, 4, 224, 224)), 1.0 / 255,
                                                    {224, 224}, {}, true);
                const float means[] = {0.3445f, 0.3803f, 0.4077f};
                const float deviations[] = {0.0915f, 0.0652f, 0.0553f};
                for (int channel = 0; channel < 3; ++channel) {
                    auto* plane = input.ptr<float>(0, channel);
                    for (int i = 0; i < 224 * 224; ++i) {
                        plane[i] = (plane[i] - means[channel]) / deviations[channel];
                    }
                }
                cv::Mat output;
                {
                    static std::mutex model_mutex;
                    std::lock_guard<std::mutex> lock(model_mutex);
                    static auto model = cv::dnn::readNetFromONNX(REMOTE_EUROSAT_MODEL);
                    model.setInput(input);
                    output = model.forward().clone();
                }
                if (output.total() != 10 || output.type() != CV_32F || !cv::checkRange(output)) {
                    throw std::runtime_error("Unexpected EuroSAT model output.");
                }
                // Order comes from the source model config and labeled dataset features.
                const std::array<const char*, 10> labels = {
                    "Forest", "River", "Highway", "AnnualCrop", "SeaLake",
                    "HerbaceousVegetation", "Industrial", "Residential", "PermanentCrop", "Pasture"
                };
                const auto* logits = output.ptr<float>();
                const auto peak = *std::max_element(logits, logits + labels.size());
                std::array<double, 10> probabilities{};
                std::array<int, 10> ranking{};
                double sum = 0;
                for (int i = 0; i < 10; ++i) {
                    ranking[i] = i;
                    probabilities[i] = std::exp(static_cast<double>(logits[i]) - peak);
                    sum += probabilities[i];
                }
                std::stable_sort(ranking.begin(), ranking.end(), [&](int a, int b) {
                    return probabilities[a] > probabilities[b];
                });
                std::string json = "{\"predictions\":[";
                for (int rank = 0; rank < 3; ++rank) {
                    if (rank) { json += ','; }
                    const auto index = ranking[rank];
                    json += std::string("{\"label\":\"") + labels[index] +
                            "\",\"probability\":" + std::to_string(probabilities[index] / sum) + '}';
                }
                response.set_content(json + "]}", "application/json");
            } catch (const std::exception& error) {
                std::cerr << "EuroSAT inference: " << error.what() << '\n';
                response.status = 503;
                response.set_content(R"({"error":"EuroSAT model unavailable. Check models/eurosat-resnet50-opencv.onnx."})",
                                     "application/json");
            }
            return;
        }

        if (histogram) {
            std::array<std::size_t, 256> counts{};
            for (int row = 0; row < image.rows; ++row) {
                const auto* pixels = image.ptr<unsigned char>(row);
                for (int col = 0; col < image.cols; ++col) {
                    ++counts[pixels[col]];
                }
            }
            std::string json = "{\"bins\":[";
            for (std::size_t index = 0; index < counts.size(); ++index) {
                if (index > 0) { json += ','; }
                json += std::to_string(counts[index]);
            }
            response.set_content(json + "]}", "application/json");
            return;
        }

        if (grayscale) {
            std::vector<unsigned char> png_bytes;
            int region_count = 0;
            try {
                if (binary) {
                    cv::Mat mask;
                    if (buildings) {
                        // Catalog runs model jobs on its single background worker.
                        static auto model = cv::dnn::readNetFromONNX(REMOTE_BUILDING_MODEL);
                        mask = tiled_classes(image, [&](const cv::Mat& tile) {
                        model.setInput(cv::dnn::blobFromImage(tile, 1.0 / 255, {512, 512}, {}, true));
                        const auto scores = model.forward();
                        if (scores.dims != 4 || scores.size[0] != 1 || scores.size[1] != 2 ||
                            scores.size[2] != 512 || scores.size[3] != 512 || scores.type() != CV_32F) {
                            throw std::runtime_error("Unexpected building model output shape.");
                        }
                        const cv::Mat background(512, 512, CV_32F,
                            const_cast<float*>(scores.ptr<float>(0, 0)));
                        const cv::Mat foreground(512, 512, CV_32F,
                            const_cast<float*>(scores.ptr<float>(0, 1)));
                        cv::Mat classes;
                        cv::compare(foreground, background, classes, cv::CMP_GT);
                        return classes;
                        });
                    } else if (automatic) {
                        threshold = static_cast<int>(
                            cv::threshold(image, mask, 0, 255, cv::THRESH_BINARY | cv::THRESH_OTSU));
                    } else {
                        cv::compare(image, cv::Scalar(threshold), mask, cv::CMP_GT);
                    }
                    cv::Mat labels, stats, centroids;
                    const int label_count = cv::connectedComponentsWithStats(
                        mask, labels, stats, centroids, 8, CV_32S);
                    std::vector<unsigned char> kept(label_count, 0);
                    for (int label = 1; label < label_count; ++label) {
                        if (stats.at<int>(label, cv::CC_STAT_AREA) >= min_region) {
                            kept[label] = 255;
                            ++region_count;
                        }
                    }

                    for (int row = 0; row < mask.rows; ++row) {
                        const auto* ids = labels.ptr<int>(row);
                        auto* pixels = mask.ptr<unsigned char>(row);
                        for (int col = 0; col < mask.cols; ++col) {
                            pixels[col] = kept[ids[col]];
                        }
                    }
                    image = mask;
                } else if (edges) {
                    cv::Mat smoothed;
                    cv::GaussianBlur(image, smoothed, cv::Size(5, 5), 0);
                    cv::Canny(smoothed, image, 50, 150);
                }
                if (cv::imencode(".png", image, png_bytes)) {
                    if (binary) {
                        response.set_header("X-Region-Count", std::to_string(region_count));
                        if (!buildings) { response.set_header("X-Threshold", std::to_string(threshold)); }
                        response.set_header("X-White-Pixels", std::to_string(cv::countNonZero(image)));
                        response.set_header("X-Total-Pixels", std::to_string(image.total()));
                    }
                    response.set_content(reinterpret_cast<const char*>(png_bytes.data()),
                                         png_bytes.size(), "image/png");
                    return;
                }
            } catch (const cv::Exception&) {
                // Return an HTTP error if the PNG encoder rejects this image.
            }
            response.status = 500;
            if (buildings) {
                response.set_header("X-Task-Error", "Check that the Panoptes ONNX model is in the models folder.");
            }
            response.set_content(R"({"error":"Unable to process this image."})", "application/json");
            return;
        }

        response.set_content("{\"width\":" + std::to_string(image.cols) +
                             ",\"height\":" + std::to_string(image.rows) + "}", "application/json");
    };

    server.Post("/api/masks/compare", [](const httplib::Request& req, httplib::Response& res) {
        try {
            auto decode = [&](const char* name) {
                if(!req.form.has_file(name)) throw std::invalid_argument("Missing mask");
                auto data=req.form.get_file(name).content;
                std::vector<unsigned char> bytes(data.begin(),data.end());
                return cv::imdecode(bytes,cv::IMREAD_GRAYSCALE);
            };
            auto result=compare_masks(decode("first"),decode("second"));
            for(int i=0;i<4;++i)
                res.set_header("X-Class-"+std::to_string(i),std::to_string(result.counts[i]));
            res.set_header("X-Regions",std::to_string(result.shared_regions));
            res.set_header("X-Width",std::to_string(result.classes.cols));
            res.set_header("X-Height",std::to_string(result.classes.rows));
            res.set_content(reinterpret_cast<const char*>(result.classes.data),result.classes.total(),"application/octet-stream");
        } catch(const std::exception&) { res.status=422; }
    });
    register_catalog_routes(server, handle_image);
    server.Post("/api/images", handle_image);
    server.Post("/api/images/grayscale", handle_image);
    server.Post("/api/images/edges", handle_image);
    server.Post("/api/images/histogram", handle_image);
    server.Post("/api/images/exg-benchmark", handle_image);
    server.Post("/api/images/flair", handle_image);
    server.Post("/api/images/land-cover", handle_image);
    server.Post("/api/images/threshold", handle_image);
}
