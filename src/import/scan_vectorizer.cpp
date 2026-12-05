#include "hw/import/scan_import.hpp"

#include <opencv2/core.hpp>
#include <opencv2/imgproc.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <new>
#include <optional>
#include <ranges>
#include <string>
#include <utility>
#include <vector>

namespace hw::import {
namespace {

using domain::Error;
using domain::ErrorCode;
using domain::Result;

constexpr std::uint64_t kMaximumCropPixels = 1'000'000U;
constexpr std::uint32_t kMaximumComponentArea = 100'000U;
constexpr std::size_t kMaximumPathCommands = 50'000U;
constexpr int kMaximumThinningIterations = 256;

[[nodiscard]] Error make_error(const ErrorCode code, std::string message)
{
    return Error{code, std::move(message)};
}

[[nodiscard]] bool valid_metrics(const profile::ProfileMetrics& metrics) noexcept
{
    return metrics.units_per_em > 0U && std::isfinite(metrics.baseline) &&
           std::isfinite(metrics.x_height) && std::isfinite(metrics.ascender) &&
           std::isfinite(metrics.descender) && metrics.baseline >= 0.0 &&
           metrics.baseline <= metrics.units_per_em && metrics.ascender > 0.0 &&
           metrics.ascender <= metrics.baseline && metrics.x_height > 0.0 &&
           metrics.x_height <= metrics.ascender && metrics.descender >= 0.0 &&
           metrics.descender <= static_cast<double>(metrics.units_per_em) - metrics.baseline;
}

[[nodiscard]] bool valid_crop(const RasterImage& raster, const PixelRect& crop) noexcept
{
    return raster.valid() && crop.width > 0U && crop.height > 0U &&
           crop.x <= raster.width && crop.y <= raster.height &&
           crop.width <= raster.width - crop.x && crop.height <= raster.height - crop.y;
}

[[nodiscard]] Result<cv::Mat> threshold_crop(const RasterImage& raster, const PixelRect& crop,
                                             const VectorizationOptions& options)
{
    const std::uint64_t crop_pixels = static_cast<std::uint64_t>(crop.width) * crop.height;
    if (crop_pixels > kMaximumCropPixels) {
        return std::unexpected{make_error(ErrorCode::resource_limit,
                                          "scan cell exceeds the vectorizer pixel limit")};
    }
    cv::Mat mask(static_cast<int>(crop.height), static_cast<int>(crop.width), CV_8UC1);
    for (std::uint32_t y = 0; y < crop.height; ++y) {
        auto* row = mask.ptr<std::uint8_t>(static_cast<int>(y));
        const std::size_t source_offset = static_cast<std::size_t>(crop.y + y) * raster.width + crop.x;
        for (std::uint32_t x = 0; x < crop.width; ++x) {
            row[x] = raster.grayscale[source_offset + x] <= options.threshold ? 255U : 0U;
        }
    }

    cv::Mat labels;
    cv::Mat stats;
    cv::Mat centroids;
    const int count = cv::connectedComponentsWithStats(mask, labels, stats, centroids, 8, CV_32S);
    if (count <= 0) {
        return std::unexpected{make_error(ErrorCode::invalid_geometry,
                                          "scan cell components could not be classified")};
    }
    std::vector<bool> keep(static_cast<std::size_t>(count), false);
    const int minimum_area = static_cast<int>(options.minimum_component_area_pixels);
    for (int label = 1; label < count; ++label) {
        keep[static_cast<std::size_t>(label)] = stats.at<int>(label, cv::CC_STAT_AREA) >= minimum_area;
    }
    std::uint64_t ink_pixels{};
    for (int y = 0; y < mask.rows; ++y) {
        auto* output = mask.ptr<std::uint8_t>(y);
        const auto* label_row = labels.ptr<int>(y);
        for (int x = 0; x < mask.cols; ++x) {
            if (!keep[static_cast<std::size_t>(label_row[x])]) {
                output[x] = 0U;
            } else {
                ++ink_pixels;
            }
        }
    }
    if (ink_pixels == 0U) {
        mask.release();
    }
    return mask;
}

void thin_zhang_suen(cv::Mat& image)
{
    if (image.empty()) return;
    cv::Mat remove_mask(image.size(), CV_8UC1, cv::Scalar{0});
    bool changed = false;
    int iteration{};
    do {
        changed = false;
        for (int phase = 0; phase < 2; ++phase) {
            remove_mask.setTo(0U);
            for (int y = 1; y < image.rows - 1; ++y) {
                const auto* above = image.ptr<std::uint8_t>(y - 1);
                const auto* current = image.ptr<std::uint8_t>(y);
                const auto* below = image.ptr<std::uint8_t>(y + 1);
                auto* remove = remove_mask.ptr<std::uint8_t>(y);
                for (int x = 1; x < image.cols - 1; ++x) {
                    if (current[x] == 0U) continue;
                    const std::array<std::uint8_t, 8> neighbors{
                        above[x], above[x + 1], current[x + 1], below[x + 1],
                        below[x], below[x - 1], current[x - 1], above[x - 1],
                    };
                    int neighbor_count{};
                    int transitions{};
                    for (std::size_t index = 0; index < neighbors.size(); ++index) {
                        neighbor_count += neighbors[index] != 0U ? 1 : 0;
                        if (neighbors[index] == 0U && neighbors[(index + 1U) % neighbors.size()] != 0U) {
                            ++transitions;
                        }
                    }
                    if (neighbor_count < 2 || neighbor_count > 6 || transitions != 1) continue;
                    const bool first_phase_ok = phase == 0
                        ? (neighbors[0] == 0U || neighbors[2] == 0U || neighbors[4] == 0U) &&
                              (neighbors[2] == 0U || neighbors[4] == 0U || neighbors[6] == 0U)
                        : (neighbors[0] == 0U || neighbors[2] == 0U || neighbors[6] == 0U) &&
                              (neighbors[0] == 0U || neighbors[4] == 0U || neighbors[6] == 0U);
                    if (first_phase_ok) remove[x] = 255U;
                }
            }
            for (int y = 1; y < image.rows - 1; ++y) {
                const auto* remove = remove_mask.ptr<std::uint8_t>(y);
                auto* current = image.ptr<std::uint8_t>(y);
                for (int x = 1; x < image.cols - 1; ++x) {
                    if (remove[x] != 0U) {
                        current[x] = 0U;
                        changed = true;
                    }
                }
            }
        }
        ++iteration;
    } while (changed && iteration < kMaximumThinningIterations);
    if (changed) image.release();
}

struct PixelPoint {
    int x{};
    int y{};
    friend bool operator==(const PixelPoint&, const PixelPoint&) = default;
};

constexpr std::array<int, 8> kNeighborX{-1, 0, 1, 1, 1, 0, -1, -1};
constexpr std::array<int, 8> kNeighborY{-1, -1, -1, 0, 1, 1, 1, 0};
constexpr std::array<std::size_t, 8> kOppositeDirection{4U, 5U, 6U, 7U, 0U, 1U, 2U, 3U};

[[nodiscard]] bool on_image(const cv::Mat& image, const int x, const int y) noexcept
{
    return x >= 0 && y >= 0 && x < image.cols && y < image.rows;
}

struct NeighborEdge {
    std::size_t direction{};
    PixelPoint point;
    std::size_t index{};
};

[[nodiscard]] std::vector<NeighborEdge> collect_neighbors(const cv::Mat& image, const PixelPoint point)
{
    std::vector<NeighborEdge> result;
    for (std::size_t direction = 0; direction < kNeighborX.size(); ++direction) {
        const int x = point.x + kNeighborX[direction];
        const int y = point.y + kNeighborY[direction];
        if (!on_image(image, x, y) || image.at<std::uint8_t>(y, x) == 0U) continue;
        const bool diagonal = kNeighborX[direction] != 0 && kNeighborY[direction] != 0;
        if (diagonal && (image.at<std::uint8_t>(point.y, x) != 0U ||
                         image.at<std::uint8_t>(y, point.x) != 0U)) {
            continue;
        }
        const std::size_t target = static_cast<std::size_t>(y) * static_cast<std::size_t>(image.cols) +
                                   static_cast<std::size_t>(x);
        result.push_back(NeighborEdge{direction, PixelPoint{x, y}, target});
    }
    return result;
}

[[nodiscard]] std::vector<std::vector<PixelPoint>> trace_skeleton(const cv::Mat& image)
{
    const std::size_t pixels = image.total();
    std::vector<std::uint8_t> visited_edges(pixels * 8U, 0U);
    const auto edge_seen = [&visited_edges](const std::size_t source, const std::size_t direction) {
        return visited_edges[source * 8U + direction] != 0U;
    };
    const auto mark_edge = [&visited_edges, &image](const std::size_t source, const std::size_t direction,
                                                    const std::size_t target) {
        visited_edges[source * 8U + direction] = 1U;
        visited_edges[target * 8U + kOppositeDirection[direction]] = 1U;
        static_cast<void>(image);
    };
    const auto trace = [&image, &edge_seen, &mark_edge](const PixelPoint start,
                                                        const NeighborEdge first) {
        std::vector<PixelPoint> path{start, first.point};
        const std::size_t start_index = static_cast<std::size_t>(start.y) *
                                            static_cast<std::size_t>(image.cols) +
                                        static_cast<std::size_t>(start.x);
        mark_edge(start_index, first.direction, first.index);
        PixelPoint current = first.point;
        std::size_t current_index = first.index;
        for (std::size_t step = 0; step < image.total(); ++step) {
            if (current == start) break;
            const auto adjacent = collect_neighbors(image, current);
            if (adjacent.size() != 2U) break;
            std::optional<NeighborEdge> next;
            for (const auto& candidate : adjacent) {
                if (!edge_seen(current_index, candidate.direction)) {
                    next = candidate;
                    break;
                }
            }
            if (!next) break;
            mark_edge(current_index, next->direction, next->index);
            current = next->point;
            current_index = next->index;
            path.push_back(current);
        }
        return path;
    };

    std::vector<std::vector<PixelPoint>> paths;
    for (int y = 0; y < image.rows; ++y) {
        for (int x = 0; x < image.cols; ++x) {
            if (image.at<std::uint8_t>(y, x) == 0U) continue;
            const PixelPoint point{x, y};
            if (collect_neighbors(image, point).size() == 2U) continue;
            const std::size_t source = static_cast<std::size_t>(y) * static_cast<std::size_t>(image.cols) +
                                       static_cast<std::size_t>(x);
            for (const auto& adjacent : collect_neighbors(image, point)) {
                if (!edge_seen(source, adjacent.direction)) {
                    paths.push_back(trace(point, adjacent));
                }
            }
        }
    }
    for (int y = 0; y < image.rows; ++y) {
        for (int x = 0; x < image.cols; ++x) {
            if (image.at<std::uint8_t>(y, x) == 0U) continue;
            const PixelPoint point{x, y};
            const std::size_t source = static_cast<std::size_t>(y) * static_cast<std::size_t>(image.cols) +
                                       static_cast<std::size_t>(x);
            for (const auto& adjacent : collect_neighbors(image, point)) {
                if (!edge_seen(source, adjacent.direction)) {
                    paths.push_back(trace(point, adjacent));
                }
            }
        }
    }
    return paths;
}

[[nodiscard]] Result<geometry::Point> to_profile_point(const cv::Point2d point,
                                                        const PixelRect& crop,
                                                        const profile::ProfileMetrics& metrics,
                                                        const double baseline,
                                                        const double advance)
{
    if (!std::isfinite(point.x) || !std::isfinite(point.y)) {
        return std::unexpected{make_error(ErrorCode::invalid_geometry,
                                          "vectorizer produced a non-finite raster point")};
    }
    const double x = point.x * advance / static_cast<double>(crop.width);
    const double y = baseline - metrics.ascender +
                     point.y * (metrics.ascender + metrics.descender) / static_cast<double>(crop.height);
    return geometry::Point{x, y};
}

[[nodiscard]] Result<geometry::Path> make_outline_path(const cv::Mat& mask, const PixelRect& crop,
                                                      const profile::ProfileMetrics& metrics,
                                                      const double baseline, const double advance,
                                                      const double tolerance)
{
    std::vector<std::vector<cv::Point>> contours;
    std::vector<cv::Vec4i> hierarchy;
    cv::findContours(mask.clone(), contours, hierarchy, cv::RETR_TREE, cv::CHAIN_APPROX_SIMPLE);
    geometry::Path path;
    for (std::size_t index = 0; index < contours.size(); ++index) {
        if (std::abs(cv::contourArea(contours[index])) < 1.0) continue;
        std::vector<cv::Point> simplified;
        cv::approxPolyDP(contours[index], simplified, tolerance, true);
        if (simplified.size() < 3U) continue;
        const std::size_t required = simplified.size() + 2U;
        if (required > kMaximumPathCommands ||
            path.commands.size() > kMaximumPathCommands - required) {
            return std::unexpected{make_error(ErrorCode::resource_limit,
                                              "vectorized outline exceeds the path command limit")};
        }
        const auto first = to_profile_point(cv::Point2d{static_cast<double>(simplified.front().x),
                                                        static_cast<double>(simplified.front().y)},
                                            crop, metrics, baseline, advance);
        if (!first) return std::unexpected{first.error()};
        path.commands.emplace_back(geometry::MoveTo{*first});
        for (std::size_t point_index = 1; point_index < simplified.size(); ++point_index) {
            const auto point = to_profile_point(cv::Point2d{
                                                    static_cast<double>(simplified[point_index].x),
                                                    static_cast<double>(simplified[point_index].y)},
                                                crop, metrics, baseline, advance);
            if (!point) return std::unexpected{point.error()};
            path.commands.emplace_back(geometry::LineTo{*point});
        }
        path.commands.emplace_back(geometry::ClosePath{});
    }
    if (path.commands.empty()) {
        return std::unexpected{make_error(ErrorCode::invalid_geometry,
                                          "nonblank scan cell did not produce a closed outline")};
    }
    return path;
}

[[nodiscard]] double median(std::vector<double>& values)
{
    if (values.empty()) return 0.0;
    const std::size_t middle = values.size() / 2U;
    std::ranges::nth_element(values, values.begin() + static_cast<std::ptrdiff_t>(middle));
    double result = values[middle];
    if (values.size() % 2U == 0U) {
        const auto lower = std::ranges::max_element(values.begin(), values.begin() +
                                                              static_cast<std::ptrdiff_t>(middle));
        result = (result + *lower) * 0.5;
    }
    return result;
}

[[nodiscard]] Result<geometry::StyledPath> make_stroke_path(
    cv::Mat& mask, const PixelRect& crop, const profile::ProfileMetrics& metrics,
    const double baseline, const double advance)
{
    cv::Mat distance;
    cv::distanceTransform(mask, distance, cv::DIST_L2, cv::DIST_MASK_PRECISE);
    thin_zhang_suen(mask);
    if (mask.empty()) {
        return std::unexpected{make_error(ErrorCode::resource_limit,
                                          "centerline thinning exceeded its iteration limit")};
    }
    auto traced = trace_skeleton(mask);
    geometry::Path path;
    std::vector<double> radii;
    std::size_t command_count{};
    for (const auto& chain : traced) {
        if (chain.size() < 2U) continue;
        const std::size_t required = chain.size() + 1U;
        if (required > kMaximumPathCommands ||
            command_count > kMaximumPathCommands - required) {
            return std::unexpected{make_error(ErrorCode::resource_limit,
                                              "vectorized centerline exceeds the path command limit")};
        }
        const auto first = to_profile_point(cv::Point2d{chain.front().x + 0.5, chain.front().y + 0.5},
                                            crop, metrics, baseline, advance);
        if (!first) return std::unexpected{first.error()};
        path.commands.emplace_back(geometry::MoveTo{*first});
        for (std::size_t index = 1; index < chain.size(); ++index) {
            const auto point = to_profile_point(cv::Point2d{chain[index].x + 0.5, chain[index].y + 0.5},
                                                crop, metrics, baseline, advance);
            if (!point) return std::unexpected{point.error()};
            path.commands.emplace_back(geometry::LineTo{*point});
            radii.push_back(static_cast<double>(distance.at<float>(chain[index].y, chain[index].x)));
        }
        command_count += chain.size() + 1U;
    }
    if (path.commands.empty()) {
        return std::unexpected{make_error(ErrorCode::invalid_geometry,
                                          "nonblank scan cell did not produce a centerline")};
    }
    const double pixels_per_unit = (metrics.ascender + metrics.descender) /
                                   static_cast<double>(crop.height);
    const double estimated_width = std::clamp(2.0 * median(radii) * pixels_per_unit, 1.0,
                                              static_cast<double>(metrics.units_per_em) * 0.25);
    geometry::Paint paint;
    paint.stroke = geometry::StrokeStyle{
        .color = geometry::Color{0U, 0U, 0U, 255U},
        .width = estimated_width,
        .line_cap = geometry::StrokeLineCap::round,
        .line_join = geometry::StrokeLineJoin::round,
        .miter_limit = 4.0,
    };
    return geometry::StyledPath{std::move(path), std::move(paint)};
}

} // namespace

Result<CellCandidate> vectorize_cell(const RasterImage& raster, const PixelRect crop,
                                    const profile::GlyphKind kind,
                                    const VectorizationOptions& options,
                                    const profile::ProfileMetrics& target_metrics)
{
    if (!valid_crop(raster, crop)) {
        return std::unexpected{make_error(ErrorCode::invalid_argument,
                                          "scan cell crop is outside the valid raster")};
    }
    if (!valid_metrics(target_metrics) ||
        (kind != profile::GlyphKind::stroke && kind != profile::GlyphKind::outline)) {
        return std::unexpected{make_error(ErrorCode::invalid_argument,
                                          "scan vectorizer kind or target profile metrics are invalid")};
    }
    if (options.threshold == 0U || options.threshold == 255U ||
        options.minimum_component_area_pixels == 0U ||
        options.minimum_component_area_pixels > kMaximumComponentArea ||
        !std::isfinite(options.simplification_tolerance_pixels) ||
        options.simplification_tolerance_pixels < 0.0 ||
        options.simplification_tolerance_pixels > 16.0 ||
        (options.baseline_units && (!std::isfinite(*options.baseline_units) ||
                                    *options.baseline_units < target_metrics.ascender ||
                                    *options.baseline_units >
                                        static_cast<double>(target_metrics.units_per_em) -
                                            target_metrics.descender)) ||
        (options.advance_units && (!std::isfinite(*options.advance_units) ||
                                   *options.advance_units <= 0.0 ||
                                   *options.advance_units > 1'000'000.0))) {
        return std::unexpected{make_error(ErrorCode::invalid_argument,
                                          "scan vectorizer threshold, simplification, baseline, or advance is invalid")};
    }

    try {
        const auto thresholded = threshold_crop(raster, crop, options);
        if (!thresholded) return std::unexpected{thresholded.error()};
        cv::Mat mask = *thresholded;
        const std::uint64_t ink_pixel_count = static_cast<std::uint64_t>(cv::countNonZero(mask));
        CellCandidate candidate;
        candidate.kind = kind;
        candidate.ink_pixel_count = ink_pixel_count;
        if (ink_pixel_count == 0U) return candidate;

        const double baseline = options.baseline_units.value_or(target_metrics.baseline);
        const double advance = options.advance_units.value_or(
            std::max(1.0, static_cast<double>(target_metrics.units_per_em) * 0.65));
        profile::GlyphVariant variant;
        variant.id = "scan-candidate";
        variant.kind = kind;
        variant.advance = advance;
        variant.baseline = baseline;
        variant.weight = 1.0;
        if (kind == profile::GlyphKind::stroke) {
            const auto stroke = make_stroke_path(mask, crop, target_metrics, baseline, advance);
            if (!stroke) return std::unexpected{stroke.error()};
            variant.paths.push_back(*stroke);
        } else {
            const auto path = make_outline_path(mask, crop, target_metrics, baseline, advance,
                                                options.simplification_tolerance_pixels);
            if (!path) return std::unexpected{path.error()};
            geometry::Paint paint;
            paint.fill = geometry::Color{0U, 0U, 0U, 255U};
            paint.fill_rule = geometry::FillRule::evenodd;
            variant.paths.push_back(geometry::StyledPath{*path, std::move(paint)});
        }
        for (const auto& path : variant.paths) {
            if (const auto valid = geometry::validate_styled_path(path); !valid) {
                return std::unexpected{valid.error()};
            }
        }
        candidate.status = CellCandidateStatus::ready;
        candidate.variant = std::move(variant);
        return candidate;
    } catch (const cv::Exception& exception) {
        return std::unexpected{make_error(ErrorCode::invalid_geometry,
                                          std::string{"OpenCV could not vectorize scan cell: "} +
                                              exception.what())};
    } catch (const std::bad_alloc&) {
        return std::unexpected{make_error(ErrorCode::resource_limit,
                                          "not enough memory to vectorize scan cell")};
    }
}

} // namespace hw::import
