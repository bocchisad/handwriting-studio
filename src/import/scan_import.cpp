#include "hw/import/scan_import.hpp"

#include "hw/import/template_symbols.hpp"

#include <opencv2/core.hpp>
#include <opencv2/imgcodecs.hpp>
#include <opencv2/imgproc.hpp>
#include <opencv2/objdetect.hpp>
#include <opencv2/objdetect/aruco_detector.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <new>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace hw::import {
namespace {

using domain::Error;
using domain::ErrorCode;
using domain::Result;

constexpr double kMillimetersPerInch = 25.4;
constexpr double kCornerTolerancePx = 2.0;

enum class EncodedFormat {
    png,
    jpeg,
    tiff,
};

struct ImageHeader {
    EncodedFormat format{};
    std::uint32_t width{};
    std::uint32_t height{};
};

struct DetectedRegistration {
    std::uint32_t page_index{};
    cv::Mat oriented_gray;
    cv::Mat image_to_page;
};

[[nodiscard]] Error make_error(const ErrorCode code, std::string message)
{
    return Error{code, std::move(message)};
}

[[nodiscard]] bool has_range(const std::span<const std::uint8_t> bytes,
                             const std::size_t offset, const std::size_t length) noexcept
{
    return offset <= bytes.size() && length <= bytes.size() - offset;
}

[[nodiscard]] std::uint16_t read_be16(const std::span<const std::uint8_t> bytes,
                                      const std::size_t offset)
{
    return static_cast<std::uint16_t>((static_cast<std::uint16_t>(bytes[offset]) << 8U) |
                                      static_cast<std::uint16_t>(bytes[offset + 1U]));
}

[[nodiscard]] std::uint32_t read_be32(const std::span<const std::uint8_t> bytes,
                                      const std::size_t offset)
{
    return (static_cast<std::uint32_t>(bytes[offset]) << 24U) |
           (static_cast<std::uint32_t>(bytes[offset + 1U]) << 16U) |
           (static_cast<std::uint32_t>(bytes[offset + 2U]) << 8U) |
           static_cast<std::uint32_t>(bytes[offset + 3U]);
}

[[nodiscard]] std::optional<std::uint64_t> read_integer(
    const std::span<const std::uint8_t> bytes, const std::size_t offset,
    const std::size_t width, const bool little_endian) noexcept
{
    if (width == 0U || width > 8U || !has_range(bytes, offset, width)) {
        return std::nullopt;
    }
    std::uint64_t result{};
    if (little_endian) {
        for (std::size_t index = 0; index < width; ++index) {
            result |= static_cast<std::uint64_t>(bytes[offset + index]) << (index * 8U);
        }
    } else {
        for (std::size_t index = 0; index < width; ++index) {
            result = (result << 8U) | bytes[offset + index];
        }
    }
    return result;
}

[[nodiscard]] Result<ImageHeader> invalid_header(const std::string_view reason)
{
    return std::unexpected{make_error(ErrorCode::parse_error,
                                      "malformed scan image header: " + std::string{reason})};
}

[[nodiscard]] Result<ImageHeader> inspect_png(const std::span<const std::uint8_t> bytes)
{
    constexpr std::array<std::uint8_t, 8> signature{137U, 80U, 78U, 71U, 13U, 10U, 26U, 10U};
    if (bytes.size() < 24U || !std::equal(signature.begin(), signature.end(), bytes.begin()) ||
        read_be32(bytes, 8U) != 13U || bytes[12U] != 'I' || bytes[13U] != 'H' ||
        bytes[14U] != 'D' || bytes[15U] != 'R') {
        return invalid_header("PNG must contain a complete IHDR chunk");
    }
    return ImageHeader{EncodedFormat::png, read_be32(bytes, 16U), read_be32(bytes, 20U)};
}

[[nodiscard]] bool is_jpeg_sof(const std::uint8_t marker) noexcept
{
    switch (marker) {
    case 0xC0U: case 0xC1U: case 0xC2U: case 0xC3U:
    case 0xC5U: case 0xC6U: case 0xC7U: case 0xC9U:
    case 0xCAU: case 0xCBU: case 0xCDU: case 0xCEU: case 0xCFU:
        return true;
    default:
        return false;
    }
}

[[nodiscard]] Result<ImageHeader> inspect_jpeg(const std::span<const std::uint8_t> bytes)
{
    if (bytes.size() < 4U || bytes[0] != 0xFFU || bytes[1] != 0xD8U) {
        return invalid_header("JPEG must start with SOI");
    }
    std::size_t cursor = 2U;
    while (cursor < bytes.size()) {
        if (bytes[cursor] != 0xFFU) {
            return invalid_header("expected a JPEG marker");
        }
        while (cursor < bytes.size() && bytes[cursor] == 0xFFU) {
            ++cursor;
        }
        if (cursor >= bytes.size()) {
            return invalid_header("truncated JPEG marker");
        }
        const std::uint8_t marker = bytes[cursor++];
        if (marker == 0xD9U || marker == 0xDAU) {
            break;
        }
        if (marker == 0x00U) {
            return invalid_header("stuffed byte occurred before JPEG scan data");
        }
        if (marker == 0x01U || (marker >= 0xD0U && marker <= 0xD7U)) {
            continue;
        }
        if (!has_range(bytes, cursor, 2U)) {
            return invalid_header("truncated JPEG segment length");
        }
        const auto length = static_cast<std::size_t>(read_be16(bytes, cursor));
        if (length < 2U || !has_range(bytes, cursor, length)) {
            return invalid_header("invalid JPEG segment length");
        }
        if (is_jpeg_sof(marker)) {
            if (length < 7U) {
                return invalid_header("short JPEG frame header");
            }
            const auto height = read_be16(bytes, cursor + 3U);
            const auto width = read_be16(bytes, cursor + 5U);
            return ImageHeader{EncodedFormat::jpeg, width, height};
        }
        cursor += length;
    }
    return invalid_header("JPEG has no supported start-of-frame segment");
}

[[nodiscard]] std::optional<std::uint64_t> tiff_scalar(
    const std::span<const std::uint8_t> bytes, const std::size_t entry_offset,
    const std::uint16_t type, const std::uint64_t count, const std::size_t value_field_width,
    const bool little_endian)
{
    std::size_t scalar_width{};
    switch (type) {
    case 3U: scalar_width = 2U; break;  // SHORT
    case 4U: case 13U: scalar_width = 4U; break;  // LONG / IFD
    case 16U: case 18U: scalar_width = 8U; break;  // LONG8 / IFD8
    default: return std::nullopt;
    }
    if (count == 0U) {
        return std::nullopt;
    }
    const std::size_t field_offset = entry_offset + (value_field_width == 4U ? 8U : 12U);
    if (count == 1U && scalar_width <= value_field_width) {
        return read_integer(bytes, field_offset, scalar_width, little_endian);
    }
    const auto value_offset = read_integer(bytes, field_offset, value_field_width, little_endian);
    if (!value_offset || *value_offset > std::numeric_limits<std::size_t>::max()) {
        return std::nullopt;
    }
    return read_integer(bytes, static_cast<std::size_t>(*value_offset), scalar_width, little_endian);
}

[[nodiscard]] Result<ImageHeader> inspect_tiff(const std::span<const std::uint8_t> bytes)
{
    if (bytes.size() < 8U) {
        return invalid_header("short TIFF header");
    }
    const bool little_endian = bytes[0] == 'I' && bytes[1] == 'I';
    const bool big_endian = bytes[0] == 'M' && bytes[1] == 'M';
    if (!little_endian && !big_endian) {
        return invalid_header("invalid TIFF byte order");
    }
    const auto version = read_integer(bytes, 2U, 2U, little_endian);
    if (!version) {
        return invalid_header("missing TIFF version");
    }

    std::size_t entry_width{};
    std::size_t value_field_width{};
    std::size_t count_width{};
    std::size_t first_ifd_field{};
    if (*version == 42U) {
        entry_width = 12U;
        value_field_width = 4U;
        count_width = 2U;
        first_ifd_field = 4U;
    } else if (*version == 43U) {
        if (bytes.size() < 16U || read_integer(bytes, 4U, 2U, little_endian) != 8U ||
            read_integer(bytes, 6U, 2U, little_endian) != 0U) {
            return invalid_header("unsupported BigTIFF offset size");
        }
        entry_width = 20U;
        value_field_width = 8U;
        count_width = 8U;
        first_ifd_field = 8U;
    } else {
        return invalid_header("unsupported TIFF version");
    }
    const auto ifd_value = read_integer(bytes, first_ifd_field, value_field_width, little_endian);
    if (!ifd_value || *ifd_value > std::numeric_limits<std::size_t>::max()) {
        return invalid_header("invalid TIFF directory offset");
    }
    const auto ifd = static_cast<std::size_t>(*ifd_value);
    const auto count_value = read_integer(bytes, ifd, count_width, little_endian);
    if (!count_value || *count_value > 4096U) {
        return invalid_header("invalid TIFF directory entry count");
    }
    const std::size_t count = static_cast<std::size_t>(*count_value);
    const std::size_t entries_offset = ifd + count_width;
    if (!has_range(bytes, entries_offset, count * entry_width)) {
        return invalid_header("truncated TIFF directory");
    }

    std::optional<std::uint64_t> width;
    std::optional<std::uint64_t> height;
    for (std::size_t index = 0; index < count; ++index) {
        const std::size_t entry = entries_offset + index * entry_width;
        const auto tag_value = read_integer(bytes, entry, 2U, little_endian);
        const auto type_value = read_integer(bytes, entry + 2U, 2U, little_endian);
        const auto number = read_integer(bytes, entry + 4U, value_field_width, little_endian);
        if (!tag_value || !type_value || !number || *type_value > std::numeric_limits<std::uint16_t>::max()) {
            return invalid_header("invalid TIFF directory entry");
        }
        if (*tag_value == 256U || *tag_value == 257U) {
            const auto value = tiff_scalar(bytes, entry, static_cast<std::uint16_t>(*type_value), *number,
                                           value_field_width, little_endian);
            if (!value) {
                return invalid_header("invalid TIFF image dimensions");
            }
            if (*tag_value == 256U) {
                width = *value;
            } else {
                height = *value;
            }
        }
    }
    if (!width || !height || *width > std::numeric_limits<std::uint32_t>::max() ||
        *height > std::numeric_limits<std::uint32_t>::max()) {
        return invalid_header("TIFF width or height is missing or out of range");
    }
    const std::size_t next_ifd = entries_offset + count * entry_width;
    const auto next_ifd_value = read_integer(bytes, next_ifd, value_field_width, little_endian);
    if (!next_ifd_value) {
        return invalid_header("TIFF directory has no complete next-directory field");
    }
    if (*next_ifd_value != 0U) {
        return std::unexpected{make_error(ErrorCode::unsupported_feature,
                                          "multi-page TIFF scans must be split into one image per page")};
    }
    return ImageHeader{EncodedFormat::tiff, static_cast<std::uint32_t>(*width),
                       static_cast<std::uint32_t>(*height)};
}

[[nodiscard]] Result<ImageHeader> inspect_header(const std::span<const std::uint8_t> bytes)
{
    constexpr std::array<std::uint8_t, 8> png_signature{137U, 80U, 78U, 71U, 13U, 10U, 26U, 10U};
    if (bytes.size() >= png_signature.size() &&
        std::equal(png_signature.begin(), png_signature.end(), bytes.begin())) {
        return inspect_png(bytes);
    }
    if (bytes.size() >= 2U && bytes[0] == 0xFFU && bytes[1] == 0xD8U) {
        return inspect_jpeg(bytes);
    }
    if (bytes.size() >= 4U &&
        ((bytes[0] == 'I' && bytes[1] == 'I' && bytes[2] == 42U && bytes[3] == 0U) ||
         (bytes[0] == 'M' && bytes[1] == 'M' && bytes[2] == 0U && bytes[3] == 42U) ||
         (bytes[0] == 'I' && bytes[1] == 'I' && bytes[2] == 43U && bytes[3] == 0U) ||
         (bytes[0] == 'M' && bytes[1] == 'M' && bytes[2] == 0U && bytes[3] == 43U))) {
        return inspect_tiff(bytes);
    }
    constexpr std::array<std::uint8_t, 6> gif_signature{'G', 'I', 'F', '8', '7', 'a'};
    constexpr std::array<std::uint8_t, 6> gif89_signature{'G', 'I', 'F', '8', '9', 'a'};
    if (bytes.size() >= 6U &&
        (std::equal(gif_signature.begin(), gif_signature.end(), bytes.begin()) ||
         std::equal(gif89_signature.begin(), gif89_signature.end(), bytes.begin()))) {
        return std::unexpected{make_error(ErrorCode::unsupported_feature,
                                          "GIF scans are not supported; use PNG, JPEG, or TIFF")};
    }
    return invalid_header("input is not PNG, JPEG, or TIFF");
}

[[nodiscard]] Result<std::uint64_t> checked_pixels(const std::uint32_t width,
                                                   const std::uint32_t height,
                                                   const std::uint64_t maximum)
{
    if (width == 0U || height == 0U) {
        return std::unexpected{make_error(ErrorCode::parse_error,
                                          "scan image width and height must be nonzero")};
    }
    const std::uint64_t pixels = static_cast<std::uint64_t>(width) * height;
    if (pixels > maximum) {
        return std::unexpected{make_error(ErrorCode::resource_limit,
                                          "scan image exceeds the decoded pixel limit")};
    }
    return pixels;
}

[[nodiscard]] Result<cv::Mat> decode_grayscale(const ScanImage& image, const ImageHeader& header)
{
    try {
        cv::Mat encoded{1, static_cast<int>(image.encoded_bytes.size()), CV_8UC1,
                        const_cast<std::uint8_t*>(image.encoded_bytes.data())};
        cv::Mat decoded = cv::imdecode(encoded, cv::IMREAD_GRAYSCALE | cv::IMREAD_IGNORE_ORIENTATION);
        if (decoded.empty() || decoded.cols != static_cast<int>(header.width) ||
            decoded.rows != static_cast<int>(header.height) || decoded.type() != CV_8UC1) {
            return std::unexpected{make_error(ErrorCode::parse_error,
                                              "scan image data is truncated or disagrees with its header")};
        }
        return decoded;
    } catch (const cv::Exception& exception) {
        return std::unexpected{make_error(ErrorCode::parse_error,
                                          std::string{"OpenCV could not decode the scan image: "} +
                                              exception.what())};
    }
}

[[nodiscard]] std::optional<std::uint32_t> page_index_from_payload(
    const io::TemplateManifest& manifest, const std::string_view payload)
{
    for (std::size_t index = 0; index < manifest.pages.size(); ++index) {
        if (make_template_qr_payload(manifest, static_cast<std::uint32_t>(index)) == payload) {
            return static_cast<std::uint32_t>(index);
        }
    }
    return std::nullopt;
}

[[nodiscard]] Result<DetectedRegistration> detect_registration(
    const cv::Mat& input, const io::TemplateManifest& manifest, const bool mirror)
{
    cv::Mat oriented = input;
    if (mirror) {
        cv::flip(input, oriented, 1);
    }

    cv::QRCodeDetector qr_detector;
    cv::Mat qr_points;
    const std::string payload = qr_detector.detectAndDecode(oriented, qr_points);
    const auto page_index = page_index_from_payload(manifest, payload);
    if (!page_index) {
        return std::unexpected{make_error(ErrorCode::invalid_argument,
                                          "scan QR is missing or belongs to a different template")};
    }
    if (qr_points.total() != 4U || qr_points.type() != CV_32FC2) {
        return std::unexpected{make_error(ErrorCode::invalid_geometry,
                                          "scan QR corners are incomplete")};
    }

    const auto dictionary = cv::aruco::getPredefinedDictionary(cv::aruco::DICT_4X4_50);
    cv::aruco::ArucoDetector aruco_detector{dictionary};
    std::vector<std::vector<cv::Point2f>> marker_corners;
    std::vector<int> marker_ids;
    aruco_detector.detectMarkers(oriented, marker_corners, marker_ids);
    if (marker_ids.size() != 4U || marker_corners.size() != marker_ids.size()) {
        return std::unexpected{make_error(ErrorCode::invalid_geometry,
                                          "scan must contain all four registration markers")};
    }

    const auto& page = manifest.pages[*page_index];
    std::array<cv::Point2f, 4> source_centers{};
    std::array<bool, 4> marker_found{};
    for (std::size_t marker_index = 0; marker_index < marker_ids.size(); ++marker_index) {
        const int id = marker_ids[marker_index];
        if (id < 0 || id >= static_cast<int>(source_centers.size()) ||
            marker_found[static_cast<std::size_t>(id)] || marker_corners[marker_index].size() != 4U) {
            return std::unexpected{make_error(ErrorCode::invalid_argument,
                                              "scan has duplicate or unknown registration marker IDs")};
        }
        marker_found[static_cast<std::size_t>(id)] = true;
        cv::Point2f center{};
        for (const auto& corner : marker_corners[marker_index]) {
            if (!std::isfinite(corner.x) || !std::isfinite(corner.y) || corner.x < 0.0F ||
                corner.y < 0.0F || corner.x > static_cast<float>(oriented.cols - 1) ||
                corner.y > static_cast<float>(oriented.rows - 1)) {
                return std::unexpected{make_error(ErrorCode::invalid_geometry,
                                                  "scan registration marker is clipped by the image boundary")};
            }
            center += corner;
        }
        source_centers[static_cast<std::size_t>(id)] = center * 0.25F;
    }
    if (std::ranges::any_of(marker_found, [](const bool found) { return !found; })) {
        return std::unexpected{make_error(ErrorCode::invalid_geometry,
                                          "scan is missing a required registration marker")};
    }
    std::vector<cv::Point2f> source_points(source_centers.begin(), source_centers.end());
    if (!cv::isContourConvex(source_points) || std::abs(cv::contourArea(source_points)) < 64.0) {
        return std::unexpected{make_error(ErrorCode::invalid_geometry,
                                          "scan registration markers form a degenerate page quadrilateral")};
    }

    // Destination points use physical millimeters for now; the final DPI scale is
    // composed into this transform after the page index and dimensions are known.
    std::vector<cv::Point2f> page_points;
    page_points.reserve(page.markers.size());
    for (const auto& marker : page.markers) {
        page_points.emplace_back(static_cast<float>(marker.center_mm.x),
                                 static_cast<float>(marker.center_mm.y));
    }
    cv::Mat pixel_to_mm = cv::getPerspectiveTransform(source_points, page_points);
    if (pixel_to_mm.empty() || pixel_to_mm.rows != 3 || pixel_to_mm.cols != 3 ||
        !cv::checkRange(pixel_to_mm) || std::abs(cv::determinant(pixel_to_mm)) < 1e-15) {
        return std::unexpected{make_error(ErrorCode::invalid_geometry,
                                          "scan registration transform is singular or non-finite")};
    }
    const cv::Mat mm_to_pixel = pixel_to_mm.inv(cv::DECOMP_LU);
    if (mm_to_pixel.empty() || !cv::checkRange(mm_to_pixel)) {
        return std::unexpected{make_error(ErrorCode::invalid_geometry,
                                          "scan registration inverse transform is invalid")};
    }

    const std::array<cv::Point2f, 4> page_corners_mm{
        cv::Point2f{0.0F, 0.0F}, cv::Point2f{static_cast<float>(page.width_mm), 0.0F},
        cv::Point2f{static_cast<float>(page.width_mm), static_cast<float>(page.height_mm)},
        cv::Point2f{0.0F, static_cast<float>(page.height_mm)},
    };
    std::vector<cv::Point2f> page_corner_input;
    const std::vector<cv::Point2f> page_corner_values(page_corners_mm.begin(), page_corners_mm.end());
    cv::perspectiveTransform(page_corner_values, page_corner_input, mm_to_pixel);
    if (page_corner_input.size() != 4U || std::ranges::any_of(page_corner_input, [&oriented](const auto& point) {
            return !std::isfinite(point.x) || !std::isfinite(point.y) ||
                   point.x < -kCornerTolerancePx || point.y < -kCornerTolerancePx ||
                   point.x > static_cast<float>(oriented.cols - 1) + kCornerTolerancePx ||
                   point.y > static_cast<float>(oriented.rows - 1) + kCornerTolerancePx;
        })) {
        return std::unexpected{make_error(ErrorCode::invalid_geometry,
                                          "scan page is cropped outside the available image")};
    }

    cv::Mat flattened_qr = qr_points.reshape(2, 1);
    const auto* qr_corners = flattened_qr.ptr<cv::Point2f>();
    cv::Point2f qr_center{};
    for (std::size_t index = 0; index < 4U; ++index) {
        qr_center += qr_corners[index];
    }
    qr_center *= 0.25F;
    std::vector<cv::Point2f> qr_center_mm;
    cv::perspectiveTransform(std::vector<cv::Point2f>{qr_center}, qr_center_mm, pixel_to_mm);
    const double qr_distance = cv::norm(qr_center_mm.front() - cv::Point2f{
        static_cast<float>(page.qr_center_mm.x), static_cast<float>(page.qr_center_mm.y)});
    if (!std::isfinite(qr_distance) || qr_distance > std::max(2.0, page.qr_size_mm * 0.5)) {
        return std::unexpected{make_error(ErrorCode::invalid_geometry,
                                          "scan QR does not match the manifest page geometry")};
    }

    // Compose millimeter coordinates with the configured rectification scale later.
    return DetectedRegistration{*page_index, std::move(oriented), std::move(pixel_to_mm)};
}

[[nodiscard]] Result<PixelRect> pixel_rectangle(const io::TemplateRectMm& rectangle,
                                                const std::uint32_t width,
                                                const std::uint32_t height,
                                                const double pixels_per_mm)
{
    const double left_value = std::floor(rectangle.x * pixels_per_mm);
    const double top_value = std::floor(rectangle.y * pixels_per_mm);
    const double right_value = std::ceil((rectangle.x + rectangle.width) * pixels_per_mm);
    const double bottom_value = std::ceil((rectangle.y + rectangle.height) * pixels_per_mm);
    if (!std::isfinite(left_value) || !std::isfinite(top_value) ||
        !std::isfinite(right_value) || !std::isfinite(bottom_value) ||
        left_value < 0.0 || top_value < 0.0 || right_value > width || bottom_value > height ||
        right_value <= left_value || bottom_value <= top_value) {
        return std::unexpected{make_error(ErrorCode::invalid_geometry,
                                          "template cell cannot be mapped to a nonempty pixel rectangle")};
    }
    return PixelRect{static_cast<std::uint32_t>(left_value), static_cast<std::uint32_t>(top_value),
                     static_cast<std::uint32_t>(right_value - left_value),
                     static_cast<std::uint32_t>(bottom_value - top_value)};
}

[[nodiscard]] Result<RegisteredPage> rectify_page(const DetectedRegistration& registration,
                                                  const io::TemplatePageManifest& page,
                                                  const ScanImportLimits& limits)
{
    const long double scale = static_cast<long double>(limits.rectified_dpi) / kMillimetersPerInch;
    const long double width_value = std::round(static_cast<long double>(page.width_mm) * scale);
    const long double height_value = std::round(static_cast<long double>(page.height_mm) * scale);
    if (limits.rectified_dpi == 0U || width_value < 1.0L || height_value < 1.0L ||
        width_value > std::numeric_limits<int>::max() || height_value > std::numeric_limits<int>::max()) {
        return std::unexpected{make_error(ErrorCode::resource_limit,
                                          "rectified page dimensions exceed supported limits")};
    }
    const auto width = static_cast<std::uint32_t>(width_value);
    const auto height = static_cast<std::uint32_t>(height_value);
    const std::uint64_t output_pixels = static_cast<std::uint64_t>(width) * height;
    if (output_pixels > limits.max_decoded_pixels) {
        return std::unexpected{make_error(ErrorCode::resource_limit,
                                          "rectified page exceeds the configured pixel limit")};
    }
    const double pixels_per_mm = static_cast<double>(limits.rectified_dpi) / kMillimetersPerInch;
    const cv::Matx33d millimeter_to_pixel{
        pixels_per_mm, 0.0, 0.0,
        0.0, pixels_per_mm, 0.0,
        0.0, 0.0, 1.0,
    };
    const cv::Mat image_to_pixels = cv::Mat{millimeter_to_pixel} * registration.image_to_page;
    if (!cv::checkRange(image_to_pixels) || std::abs(cv::determinant(image_to_pixels)) < 1e-15) {
        return std::unexpected{make_error(ErrorCode::invalid_geometry,
                                          "rectified scan transform is invalid")};
    }
    cv::Mat rectified;
    try {
        cv::warpPerspective(registration.oriented_gray, rectified, image_to_pixels,
                            cv::Size{static_cast<int>(width), static_cast<int>(height)},
                            cv::INTER_LINEAR, cv::BORDER_CONSTANT, cv::Scalar{255});
    } catch (const cv::Exception& exception) {
        return std::unexpected{make_error(ErrorCode::invalid_geometry,
                                          std::string{"OpenCV could not rectify scan page: "} +
                                              exception.what())};
    }
    if (rectified.empty() || rectified.type() != CV_8UC1 || rectified.cols != static_cast<int>(width) ||
        rectified.rows != static_cast<int>(height)) {
        return std::unexpected{make_error(ErrorCode::invalid_geometry,
                                          "OpenCV returned an invalid rectified page")};
    }

    RegisteredPage result;
    result.page_index = registration.page_index;
    result.raster.width = width;
    result.raster.height = height;
    result.raster.grayscale.resize(static_cast<std::size_t>(output_pixels));
    for (std::uint32_t row = 0; row < height; ++row) {
        const auto* source = rectified.ptr<std::uint8_t>(static_cast<int>(row));
        std::copy_n(source, width, result.raster.grayscale.begin() +
                                      static_cast<std::ptrdiff_t>(row) * width);
    }
    result.cells.reserve(page.cells.size());
    for (const auto& cell : page.cells) {
        const auto crop = pixel_rectangle(cell.em_rect_mm, width, height, pixels_per_mm);
        if (!crop) {
            return std::unexpected{crop.error()};
        }
        result.cells.push_back(RegisteredCell{cell.id, cell.glyph_key, *crop});
    }
    return result;
}

} // namespace

bool RasterImage::valid() const noexcept
{
    if (width == 0U || height == 0U) {
        return false;
    }
    const std::uint64_t pixels = static_cast<std::uint64_t>(width) * height;
    return pixels <= std::numeric_limits<std::size_t>::max() && grayscale.size() == pixels;
}

std::uint8_t RasterImage::pixel(const std::uint32_t x, const std::uint32_t y) const noexcept
{
    if (!valid() || x >= width || y >= height) {
        return 255U;
    }
    return grayscale[static_cast<std::size_t>(y) * width + x];
}

Result<RegisteredScanBatch> register_scan_pages(const io::TemplateManifest& manifest,
                                                const std::span<const ScanImage> images,
                                                const ScanImportLimits& limits,
                                                const std::stop_token stop_token)
{
    const auto cancelled = [&stop_token]() -> Result<void> {
        return stop_token.stop_requested()
            ? Result<void>{std::unexpected{make_error(ErrorCode::operation_cancelled,
                                                       "scan registration was cancelled")}}
            : Result<void>{};
    };
    if (const auto stopped = cancelled(); !stopped) return std::unexpected{stopped.error()};
    if (const auto valid = io::validate_template_manifest(manifest); !valid) {
        return std::unexpected{valid.error()};
    }
    if (const auto stopped = cancelled(); !stopped) return std::unexpected{stopped.error()};
    if (images.empty() || images.size() > manifest.pages.size() || limits.max_encoded_bytes == 0U ||
        limits.max_batch_encoded_bytes == 0U ||
        limits.max_decoded_pixels == 0U || limits.max_batch_raster_pixels == 0U ||
        limits.rectified_dpi == 0U) {
        return std::unexpected{make_error(ErrorCode::invalid_argument,
                                          "scan batch or configured image limits are invalid")};
    }

    try {
        RegisteredScanBatch batch;
        std::vector<std::optional<RegisteredPage>> pages(manifest.pages.size());
        std::size_t committed_encoded_bytes{};
        std::uint64_t committed_raster_pixels{};
        for (const auto& image : images) {
            if (const auto stopped = cancelled(); !stopped) return std::unexpected{stopped.error()};
            if (image.encoded_bytes.empty()) {
                return std::unexpected{make_error(ErrorCode::parse_error, "encoded scan image is empty")};
            }
            if (image.encoded_bytes.size() > limits.max_encoded_bytes ||
                image.encoded_bytes.size() > static_cast<std::size_t>(std::numeric_limits<int>::max())) {
                return std::unexpected{make_error(ErrorCode::resource_limit,
                                                  "encoded scan exceeds the byte limit")};
            }
            if (image.encoded_bytes.size() > limits.max_batch_encoded_bytes -
                                                 std::min(committed_encoded_bytes,
                                                          limits.max_batch_encoded_bytes)) {
                return std::unexpected{make_error(ErrorCode::resource_limit,
                                                  "scan batch exceeds the aggregate encoded byte limit")};
            }
            committed_encoded_bytes += image.encoded_bytes.size();
            const auto header = inspect_header(image.encoded_bytes);
            if (!header) {
                return std::unexpected{header.error()};
            }
            if (const auto stopped = cancelled(); !stopped) return std::unexpected{stopped.error()};
            const auto source_pixels = checked_pixels(header->width, header->height,
                                                       limits.max_decoded_pixels);
            if (!source_pixels) {
                return std::unexpected{source_pixels.error()};
            }
            if (*source_pixels > limits.max_batch_raster_pixels -
                                     std::min(committed_raster_pixels, limits.max_batch_raster_pixels)) {
                return std::unexpected{make_error(ErrorCode::resource_limit,
                                                  "scan batch exceeds the aggregate raster pixel limit")};
            }
            const auto decoded = decode_grayscale(image, *header);
            if (!decoded) {
                return std::unexpected{decoded.error()};
            }
            if (const auto stopped = cancelled(); !stopped) return std::unexpected{stopped.error()};

            std::optional<DetectedRegistration> detected;
            Error detection_error{ErrorCode::invalid_geometry,
                                  "scan registration markers could not be detected"};
            try {
                for (const bool mirror : {false, true}) {
                    if (stop_token.stop_requested()) {
                        return std::unexpected{make_error(ErrorCode::operation_cancelled,
                                                          "scan registration was cancelled")};
                    }
                    const auto attempt = detect_registration(*decoded, manifest, mirror);
                    if (attempt) {
                        detected = *attempt;
                        break;
                    }
                    detection_error = attempt.error();
                }
            } catch (const cv::Exception& exception) {
                return std::unexpected{make_error(ErrorCode::invalid_geometry,
                                                  std::string{"OpenCV could not register scan markers: "} +
                                                      exception.what())};
            }
            if (!detected) {
                return std::unexpected{std::move(detection_error)};
            }
            if (const auto stopped = cancelled(); !stopped) return std::unexpected{stopped.error()};
            if (pages[detected->page_index].has_value()) {
                return std::unexpected{make_error(ErrorCode::duplicate_id,
                                                  "scan batch contains a duplicate template page index")};
            }
            const auto rectified = rectify_page(*detected, manifest.pages[detected->page_index], limits);
            if (!rectified) {
                return std::unexpected{rectified.error()};
            }
            if (const auto stopped = cancelled(); !stopped) return std::unexpected{stopped.error()};
            const std::uint64_t rectified_pixels = static_cast<std::uint64_t>(rectified->raster.width) *
                                                   rectified->raster.height;
            if (rectified_pixels > limits.max_batch_raster_pixels -
                                       std::min(committed_raster_pixels, limits.max_batch_raster_pixels) ||
                *source_pixels > limits.max_batch_raster_pixels -
                                     std::min(committed_raster_pixels + rectified_pixels,
                                              limits.max_batch_raster_pixels)) {
                return std::unexpected{make_error(ErrorCode::resource_limit,
                                                  "scan batch exceeds the aggregate raster pixel limit")};
            }
            committed_raster_pixels += rectified_pixels;
            pages[detected->page_index] = *rectified;
        }

        for (std::size_t page_index = 0; page_index < pages.size(); ++page_index) {
            if (const auto stopped = cancelled(); !stopped) return std::unexpected{stopped.error()};
            if (pages[page_index]) {
                batch.pages.push_back(std::move(*pages[page_index]));
            } else {
                batch.missing_page_indexes.push_back(static_cast<std::uint32_t>(page_index));
            }
        }
        return batch;
    } catch (const std::bad_alloc&) {
        return std::unexpected{make_error(ErrorCode::resource_limit,
                                          "not enough memory to register scan batch")};
    } catch (const cv::Exception& exception) {
        return std::unexpected{make_error(ErrorCode::invalid_geometry,
                                          std::string{"OpenCV could not process scan batch: "} +
                                              exception.what())};
    }
}

} // namespace hw::import
