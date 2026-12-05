#include "hw/import/template_symbols.hpp"

#include <opencv2/core.hpp>
#include <opencv2/objdetect.hpp>
#include <opencv2/objdetect/aruco_detector.hpp>

#include <limits>
#include <string>
#include <utility>

namespace hw::import {
namespace {

using domain::Error;
using domain::ErrorCode;
using domain::Result;

[[nodiscard]] Error make_error(const ErrorCode code, std::string message)
{
    return Error{code, std::move(message)};
}

[[nodiscard]] Result<TemplateSymbolPattern> to_pattern(const cv::Mat& image)
{
    if (image.empty() || image.type() != CV_8UC1 || image.rows <= 0 || image.cols <= 0 ||
        static_cast<std::uint64_t>(image.rows) > std::numeric_limits<std::uint32_t>::max() ||
        static_cast<std::uint64_t>(image.cols) > std::numeric_limits<std::uint32_t>::max()) {
        return std::unexpected{make_error(ErrorCode::invalid_geometry,
                                          "OpenCV returned an invalid template symbol matrix")};
    }
    TemplateSymbolPattern pattern;
    pattern.rows = static_cast<std::uint32_t>(image.rows);
    pattern.columns = static_cast<std::uint32_t>(image.cols);
    pattern.modules.reserve(static_cast<std::size_t>(pattern.rows) * pattern.columns);
    for (int row = 0; row < image.rows; ++row) {
        for (int column = 0; column < image.cols; ++column) {
            pattern.modules.push_back(image.at<std::uint8_t>(row, column) < 128U ? 1U : 0U);
        }
    }
    return pattern;
}

} // namespace

bool TemplateSymbolPattern::is_black(const std::uint32_t row, const std::uint32_t column) const noexcept
{
    if (row >= rows || column >= columns) {
        return false;
    }
    const auto index = static_cast<std::size_t>(row) * columns + column;
    return index < modules.size() && modules[index] != 0U;
}

std::string make_template_qr_payload(const io::TemplateManifest& manifest,
                                     const std::uint32_t page_index)
{
    return "HWT/1|" + manifest.template_id + "|" + std::to_string(page_index) + "|" +
           std::to_string(manifest.pages.size());
}

Result<TemplateSymbols> make_template_symbols(const io::TemplateManifest& manifest,
                                              const std::uint32_t page_index)
{
    if (const auto valid = io::validate_template_manifest(manifest); !valid) {
        return std::unexpected{valid.error()};
    }
    if (page_index >= manifest.pages.size()) {
        return std::unexpected{make_error(ErrorCode::invalid_argument,
                                          "template symbol page index is out of range")};
    }
    try {
        TemplateSymbols result;
        result.qr_payload = make_template_qr_payload(manifest, page_index);
        cv::QRCodeEncoder::Params parameters;
        parameters.correction_level = cv::QRCodeEncoder::CORRECT_LEVEL_M;
        parameters.mode = cv::QRCodeEncoder::MODE_BYTE;
        const auto encoder = cv::QRCodeEncoder::create(parameters);
        if (encoder.empty()) {
            return std::unexpected{make_error(ErrorCode::unsupported_feature,
                                              "OpenCV QR encoder is unavailable")};
        }
        cv::Mat qr;
        encoder->encode(result.qr_payload, qr);
        const auto qr_pattern = to_pattern(qr);
        if (!qr_pattern) {
            return std::unexpected{qr_pattern.error()};
        }
        result.qr = *qr_pattern;

        const auto dictionary = cv::aruco::getPredefinedDictionary(cv::aruco::DICT_4X4_50);
        for (std::uint32_t marker_id = 0; marker_id < result.aruco.size(); ++marker_id) {
            cv::Mat marker;
            // A 4x4 dictionary marker is a six-module image including its one-module black border.
            cv::aruco::generateImageMarker(dictionary, static_cast<int>(marker_id), 6, marker);
            const auto marker_pattern = to_pattern(marker);
            if (!marker_pattern) {
                return std::unexpected{marker_pattern.error()};
            }
            result.aruco[marker_id] = *marker_pattern;
        }
        return result;
    } catch (const cv::Exception& exception) {
        return std::unexpected{make_error(ErrorCode::unsupported_feature,
                                          std::string{"OpenCV could not encode template symbols: "} +
                                              exception.what())};
    }
}

} // namespace hw::import
