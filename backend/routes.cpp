#include "routes.hpp"
#include "catalog.hpp"
#include <httplib.h>
#include <array>
#include <charconv>
#include <opencv2/imgcodecs.hpp>
#include <opencv2/imgproc.hpp>
#include <string>
#include <vector>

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

        const bool png = file.content.compare(0, 8, "\x89PNG\r\n\x1a\n", 8) == 0;
        const bool jpeg = file.content.compare(0, 3, "\xff\xd8\xff", 3) == 0;
        if (!png && !jpeg) {
            response.status = 415;
            response.set_content(R"({"error":"Only PNG and JPEG images are supported."})", "application/json");
            return;
        }

        const bool binary = request.path == "/api/images/threshold";
        const bool edges = request.path == "/api/images/edges";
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
        if (binary && !automatic) {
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
        const int mode = grayscale ? cv::IMREAD_GRAYSCALE : cv::IMREAD_COLOR;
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
                    if (automatic) {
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
                        response.set_header("X-Threshold", std::to_string(threshold));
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
            response.set_content(R"({"error":"Unable to process this image."})", "application/json");
            return;
        }

        response.set_content("{\"width\":" + std::to_string(image.cols) +
                             ",\"height\":" + std::to_string(image.rows) + "}", "application/json");
    };

    register_catalog_routes(server, handle_image);
    server.Post("/api/images", handle_image);
    server.Post("/api/images/grayscale", handle_image);
    server.Post("/api/images/edges", handle_image);
    server.Post("/api/images/histogram", handle_image);
    server.Post("/api/images/threshold", handle_image);
}
