#include "hw/application/project_store.hpp"

#include "hw/unicode/text.hpp"

#include <nlohmann/json.hpp>
#include <openssl/evp.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <map>
#include <filesystem>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace hw::application {
namespace {

using Json = nlohmann::json;
using domain::Error;
using domain::ErrorCode;
using domain::Result;
using io::ArchiveEntry;

constexpr std::string_view kManifestName{"manifest.json"};
constexpr std::string_view kProjectName{"project.json"};
constexpr std::string_view kSceneName{"scene.json"};
constexpr std::string_view kProfilePrefix{"profile/"};

[[nodiscard]] Error make_error(const ErrorCode code, std::string message)
{
    return Error{code, std::move(message)};
}

class StagingDirectory final {
public:
    explicit StagingDirectory(std::filesystem::path path) : path_{std::move(path)} {}
    ~StagingDirectory()
    {
        if (active_) {
            std::error_code ignored;
            std::filesystem::remove_all(path_, ignored);
        }
    }
    StagingDirectory(const StagingDirectory&) = delete;
    StagingDirectory& operator=(const StagingDirectory&) = delete;
    StagingDirectory(StagingDirectory&& other) noexcept
        : path_{std::move(other.path_)}, active_{std::exchange(other.active_, false)} {}
    StagingDirectory& operator=(StagingDirectory&&) = delete;

    [[nodiscard]] const std::filesystem::path& path() const noexcept { return path_; }
    void preserve() noexcept { active_ = false; }

private:
    std::filesystem::path path_;
    bool active_{true};
};

[[nodiscard]] Result<StagingDirectory> make_staging_directory(
    const std::filesystem::path& destination)
{
    static std::atomic<std::uint64_t> serial{};
    auto parent = destination.parent_path();
    if (parent.empty()) parent = ".";
    const auto timestamp = std::chrono::steady_clock::now().time_since_epoch().count();
    for (unsigned int attempt = 0; attempt < 64U; ++attempt) {
        const auto candidate = parent / (".hwstudio-project-stage." + std::to_string(timestamp) + "." +
                                         std::to_string(serial.fetch_add(1U, std::memory_order_relaxed)));
        std::error_code error;
        if (std::filesystem::create_directory(candidate, error)) {
            return StagingDirectory{candidate};
        }
        if (error && error != std::errc::file_exists) {
            return std::unexpected{make_error(ErrorCode::io_error,
                "cannot create project staging directory: " + error.message())};
        }
    }
    return std::unexpected{make_error(ErrorCode::io_error,
        "cannot reserve a unique project staging directory")};
}

[[nodiscard]] Result<bool> is_regular_file_or_absent(
    const std::filesystem::path& path, const std::string_view description)
{
    std::error_code error;
    const auto status = std::filesystem::symlink_status(path, error);
    if (error == std::errc::no_such_file_or_directory || status.type() == std::filesystem::file_type::not_found) {
        return false;
    }
    if (error) {
        return std::unexpected{make_error(ErrorCode::io_error,
            "cannot inspect " + std::string{description} + ": " + error.message())};
    }
    if (!std::filesystem::is_regular_file(status)) {
        return std::unexpected{make_error(ErrorCode::invalid_argument,
            std::string{description} + " must be a regular non-symlink file")};
    }
    return true;
}

[[nodiscard]] Result<void> verify_file_state(
    const std::filesystem::path& path, const bool expected_to_exist,
    const std::vector<std::byte>& expected_bytes, const std::size_t max_bytes,
    const std::string_view description)
{
    const auto exists = is_regular_file_or_absent(path, description);
    if (!exists) return std::unexpected{exists.error()};
    if (*exists != expected_to_exist) {
        return std::unexpected{make_error(ErrorCode::io_error,
            std::string{description} + " changed while the save was being prepared")};
    }
    if (!expected_to_exist) return {};
    const auto bytes = io::read_regular_file_bounded(path, max_bytes);
    if (!bytes) return std::unexpected{bytes.error()};
    if (*bytes != expected_bytes) {
        return std::unexpected{make_error(ErrorCode::io_error,
            std::string{description} + " changed while the save was being prepared")};
    }
    return {};
}

[[nodiscard]] Result<std::string> bytes_to_string(const std::vector<std::byte>& bytes)
{
    try {
        if (bytes.empty()) return std::string{};
        return std::string{reinterpret_cast<const char*>(bytes.data()), bytes.size()};
    } catch (const std::bad_alloc&) {
        return std::unexpected{make_error(ErrorCode::resource_limit, "not enough memory to read project entry")};
    }
}

[[nodiscard]] std::vector<std::byte> string_to_bytes(const std::string& text)
{
    const auto* begin = reinterpret_cast<const std::byte*>(text.data());
    return {begin, begin + static_cast<std::ptrdiff_t>(text.size())};
}

[[nodiscard]] bool valid_uuid(const std::string_view value) noexcept
{
    if (value.size() != 36U) {
        return false;
    }
    for (std::size_t index = 0; index < value.size(); ++index) {
        if (index == 8U || index == 13U || index == 18U || index == 23U) {
            if (value[index] != '-') {
                return false;
            }
            continue;
        }
        const char character = value[index];
        if (!((character >= '0' && character <= '9') ||
              (character >= 'a' && character <= 'f') ||
              (character >= 'A' && character <= 'F'))) {
            return false;
        }
    }
    return true;
}

[[nodiscard]] bool valid_sha256(const std::string_view value) noexcept
{
    return value.size() == 64U && std::ranges::all_of(value, [](const char character) {
        return (character >= '0' && character <= '9') || (character >= 'a' && character <= 'f');
    });
}

[[nodiscard]] bool valid_stable_id(const std::string_view value) noexcept
{
    return !value.empty() && value.size() <= 64U && std::ranges::all_of(value, [](const char character) {
        return (character >= 'a' && character <= 'z') ||
               (character >= 'A' && character <= 'Z') ||
               (character >= '0' && character <= '9') || character == '-' || character == '_';
    });
}

[[nodiscard]] Result<std::string> sha256_hex(const std::vector<std::byte>& bytes)
{
    std::array<unsigned char, EVP_MAX_MD_SIZE> digest{};
    unsigned int digest_size = 0;
    if (EVP_Digest(bytes.data(), bytes.size(), digest.data(), &digest_size, EVP_sha256(), nullptr) != 1 ||
        digest_size != 32U) {
        return std::unexpected{make_error(ErrorCode::io_error, "OpenSSL could not calculate project SHA-256")};
    }
    constexpr char digits[] = "0123456789abcdef";
    std::string result;
    result.reserve(64U);
    for (unsigned int index = 0; index < digest_size; ++index) {
        result.push_back(digits[digest[index] >> 4U]);
        result.push_back(digits[digest[index] & 0x0fU]);
    }
    return result;
}

[[nodiscard]] Result<Json> parse_bounded_json(const std::string_view text,
                                              const std::size_t max_bytes,
                                              const std::size_t max_depth,
                                              const std::string_view entry_name)
{
    if (text.size() > max_bytes) {
        return std::unexpected{make_error(ErrorCode::resource_limit,
            std::string{entry_name} + " exceeds configured JSON byte limit")};
    }
    bool in_string = false;
    bool escaped = false;
    std::size_t depth = 0;
    for (const char character : text) {
        if (in_string) {
            if (escaped) {
                escaped = false;
            } else if (character == '\\') {
                escaped = true;
            } else if (character == '"') {
                in_string = false;
            }
        } else if (character == '"') {
            in_string = true;
        } else if (character == '{' || character == '[') {
            if (++depth > max_depth) {
                return std::unexpected{make_error(ErrorCode::resource_limit,
                    std::string{entry_name} + " nesting depth exceeds configured limit")};
            }
        } else if (character == '}' || character == ']') {
            if (depth > 0U) {
                --depth;
            }
        }
    }

    std::vector<std::set<std::string>> object_keys;
    bool duplicate_key = false;
    try {
        const auto callback = [&](const int, const Json::parse_event_t event, Json& value) {
            if (event == Json::parse_event_t::object_start) {
                object_keys.emplace_back();
            } else if (event == Json::parse_event_t::key) {
                if (object_keys.empty() || !object_keys.back().insert(value.get<std::string>()).second) {
                    duplicate_key = true;
                }
            } else if (event == Json::parse_event_t::object_end && !object_keys.empty()) {
                object_keys.pop_back();
            }
            return true;
        };
        Json parsed = Json::parse(text.begin(), text.end(), callback, true, false);
        if (duplicate_key) {
            return std::unexpected{make_error(ErrorCode::parse_error,
                std::string{entry_name} + " contains duplicate object keys")};
        }
        return parsed;
    } catch (const std::bad_alloc&) {
        return std::unexpected{make_error(ErrorCode::resource_limit,
            "not enough memory to parse " + std::string{entry_name})};
    } catch (const Json::exception& exception) {
        return std::unexpected{make_error(ErrorCode::parse_error,
            "malformed " + std::string{entry_name} + ": " + exception.what())};
    }
}

[[nodiscard]] Result<void> require_fields(const Json& value,
                                          const std::initializer_list<std::string_view> required,
                                          const std::initializer_list<std::string_view> allowed,
                                          const std::string_view context)
{
    if (!value.is_object()) {
        return std::unexpected{make_error(ErrorCode::parse_error,
            std::string{context} + " must be a JSON object")};
    }
    for (const auto field : required) {
        if (!value.contains(field)) {
            return std::unexpected{make_error(ErrorCode::parse_error,
                std::string{context} + " is missing field '" + std::string{field} + "'")};
        }
    }
    for (auto iterator = value.begin(); iterator != value.end(); ++iterator) {
        if (std::ranges::find(allowed, std::string_view{iterator.key()}) == allowed.end()) {
            return std::unexpected{make_error(ErrorCode::parse_error,
                std::string{context} + " contains unsupported field '" + iterator.key() + "'")};
        }
    }
    return {};
}

[[nodiscard]] Result<std::string> json_string(const Json& value,
                                              const std::string_view field,
                                              const std::string_view context)
{
    if (!value.contains(field) || !value[field].is_string()) {
        return std::unexpected{make_error(ErrorCode::parse_error,
            std::string{context} + " field '" + std::string{field} + "' must be a string")};
    }
    return value[field].get<std::string>();
}

[[nodiscard]] Result<std::uint64_t> json_unsigned(const Json& value,
                                                  const std::string_view field,
                                                  const std::string_view context)
{
    if (!value.contains(field)) {
        return std::unexpected{make_error(ErrorCode::parse_error,
            std::string{context} + " is missing field '" + std::string{field} + "'")};
    }
    const Json& number = value[field];
    if (number.is_number_unsigned()) {
        return number.get<std::uint64_t>();
    }
    if (number.is_number_integer()) {
        const auto signed_value = number.get<std::int64_t>();
        if (signed_value >= 0) {
            return static_cast<std::uint64_t>(signed_value);
        }
    }
    return std::unexpected{make_error(ErrorCode::parse_error,
        std::string{context} + " field '" + std::string{field} + "' must be a nonnegative integer")};
}

[[nodiscard]] Result<std::size_t> json_size(const Json& value,
                                            const std::string_view field,
                                            const std::string_view context)
{
    const auto number = json_unsigned(value, field, context);
    if (!number) {
        return std::unexpected{number.error()};
    }
    if (*number > std::numeric_limits<std::size_t>::max()) {
        return std::unexpected{make_error(ErrorCode::resource_limit,
            std::string{context} + " field '" + std::string{field} + "' exceeds this platform's size limit")};
    }
    return static_cast<std::size_t>(*number);
}

[[nodiscard]] Result<double> json_number(const Json& value,
                                         const std::string_view field,
                                         const std::string_view context)
{
    if (!value.contains(field) || !value[field].is_number()) {
        return std::unexpected{make_error(ErrorCode::parse_error,
            std::string{context} + " field '" + std::string{field} + "' must be numeric")};
    }
    const double number = value[field].get<double>();
    if (!std::isfinite(number)) {
        return std::unexpected{make_error(ErrorCode::invalid_argument,
            std::string{context} + " field '" + std::string{field} + "' must be finite")};
    }
    return number;
}

[[nodiscard]] Result<std::uint64_t> decimal_string_u64(const std::string_view value,
                                                       const std::string_view context)
{
    std::uint64_t parsed_value{};
    const auto parsed = std::from_chars(value.data(), value.data() + value.size(), parsed_value);
    if (value.empty() || parsed.ec != std::errc{} || parsed.ptr != value.data() + value.size()) {
        return std::unexpected{make_error(ErrorCode::parse_error,
            std::string{context} + " must be an unsigned decimal string")};
    }
    return parsed_value;
}

[[nodiscard]] Result<Json> settings_json(const engine::GenerationSettings& settings)
{
    Json result = Json::object();
    result["page_width_mm"] = settings.page_width_mm;
    result["page_height_mm"] = settings.page_height_mm;
    result["margin_left_mm"] = settings.margin_left_mm;
    result["margin_right_mm"] = settings.margin_right_mm;
    result["margin_top_mm"] = settings.margin_top_mm;
    result["margin_bottom_mm"] = settings.margin_bottom_mm;
    result["em_size_mm"] = settings.em_size_mm;
    result["line_height_mm"] = settings.line_height_mm;
    result["space_width_em"] = settings.space_width_em;
    result["missing_glyph_advance_em"] = settings.missing_glyph_advance_em;
    result["tab_columns"] = settings.tab_columns;
    result["min_scale"] = settings.min_scale;
    result["max_scale"] = settings.max_scale;
    result["min_shear"] = settings.min_shear;
    result["max_shear"] = settings.max_shear;
    result["min_tracking_mm"] = settings.min_tracking_mm;
    result["max_tracking_mm"] = settings.max_tracking_mm;
    result["seed"] = std::to_string(settings.seed);
    result["algorithm_version"] = settings.algorithm_version;
    result["max_pages"] = settings.max_pages;
    result["max_input_bytes"] = settings.max_input_bytes;
    result["max_glyphs"] = settings.max_glyphs;
    result["max_tokens"] = settings.max_tokens;
    result["cursive_preset_id"] = settings.cursive_preset_id
        ? Json(*settings.cursive_preset_id) : Json(nullptr);
    return result;
}

[[nodiscard]] Json appearance_json(const DocumentAppearance& appearance)
{
    return Json{
        {"background_style", page_background_style_name(appearance.background_style)},
        {"page_color", page_color_to_hex(appearance.page_color)},
    };
}

[[nodiscard]] Result<DocumentAppearance> parse_appearance(const Json& value)
{
    if (const auto fields = require_fields(value, {"background_style", "page_color"},
            {"background_style", "page_color"}, "project appearance"); !fields) {
        return std::unexpected{fields.error()};
    }
    const auto style_name = json_string(value, "background_style", "project appearance");
    const auto color_name = json_string(value, "page_color", "project appearance");
    if (!style_name || !color_name) {
        return std::unexpected{!style_name ? style_name.error() : color_name.error()};
    }
    const auto style = parse_page_background_style(*style_name);
    const auto color = parse_page_color(*color_name);
    if (!style || !color) {
        return std::unexpected{!style ? style.error() : color.error()};
    }
    DocumentAppearance result{*style, *color};
    if (const auto valid = validate_document_appearance(result); !valid) {
        return std::unexpected{valid.error()};
    }
    return result;
}

[[nodiscard]] Result<engine::GenerationSettings> parse_settings(const Json& value)
{
    constexpr std::array<std::string_view, 23> required_fields{
        "page_width_mm", "page_height_mm", "margin_left_mm", "margin_right_mm", "margin_top_mm",
        "margin_bottom_mm", "em_size_mm", "line_height_mm", "space_width_em", "missing_glyph_advance_em",
        "tab_columns", "min_scale", "max_scale", "min_shear", "max_shear", "min_tracking_mm",
        "max_tracking_mm", "seed", "algorithm_version", "max_pages", "max_input_bytes", "max_glyphs",
        "max_tokens"};
    if (!value.is_object()) {
        return std::unexpected{make_error(ErrorCode::parse_error, "project settings must be a JSON object")};
    }
    for (const auto field : required_fields) {
        if (!value.contains(field)) {
            return std::unexpected{make_error(ErrorCode::parse_error,
                "project settings are missing field '" + std::string{field} + "'")};
        }
    }
    for (auto iterator = value.begin(); iterator != value.end(); ++iterator) {
        if (std::ranges::find(required_fields, std::string_view{iterator.key()}) == required_fields.end() &&
            iterator.key() != "cursive_preset_id") {
            return std::unexpected{make_error(ErrorCode::parse_error,
                "project settings contain unsupported field '" + iterator.key() + "'")};
        }
    }

    engine::GenerationSettings settings;
    if (value.contains("cursive_preset_id") && !value["cursive_preset_id"].is_null()) {
        if (!value["cursive_preset_id"].is_string()) {
            return std::unexpected{make_error(ErrorCode::parse_error,
                                              "project settings cursive_preset_id must be a string or null")};
        }
        settings.cursive_preset_id = value["cursive_preset_id"].get<std::string>();
        if (!valid_stable_id(*settings.cursive_preset_id)) {
            return std::unexpected{make_error(ErrorCode::parse_error,
                                              "project settings cursive_preset_id is invalid")};
        }
    }
    const auto set_double = [&](const std::string_view field, double engine::GenerationSettings::*member) -> Result<void> {
        const auto parsed = json_number(value, field, "project settings");
        if (!parsed) return std::unexpected{parsed.error()};
        settings.*member = *parsed;
        return {};
    };
    constexpr std::array<std::pair<std::string_view, double engine::GenerationSettings::*>, 16> doubles{{
        {"page_width_mm", &engine::GenerationSettings::page_width_mm},
        {"page_height_mm", &engine::GenerationSettings::page_height_mm},
        {"margin_left_mm", &engine::GenerationSettings::margin_left_mm},
        {"margin_right_mm", &engine::GenerationSettings::margin_right_mm},
        {"margin_top_mm", &engine::GenerationSettings::margin_top_mm},
        {"margin_bottom_mm", &engine::GenerationSettings::margin_bottom_mm},
        {"em_size_mm", &engine::GenerationSettings::em_size_mm},
        {"line_height_mm", &engine::GenerationSettings::line_height_mm},
        {"space_width_em", &engine::GenerationSettings::space_width_em},
        {"missing_glyph_advance_em", &engine::GenerationSettings::missing_glyph_advance_em},
        {"min_scale", &engine::GenerationSettings::min_scale},
        {"max_scale", &engine::GenerationSettings::max_scale},
        {"min_shear", &engine::GenerationSettings::min_shear},
        {"max_shear", &engine::GenerationSettings::max_shear},
        {"min_tracking_mm", &engine::GenerationSettings::min_tracking_mm},
        {"max_tracking_mm", &engine::GenerationSettings::max_tracking_mm},
    }};
    for (const auto& [field, member] : doubles) {
        if (const auto parsed = set_double(field, member); !parsed) {
            return std::unexpected{parsed.error()};
        }
    }
    const auto set_u32 = [&](const std::string_view field, std::uint32_t& destination) -> Result<void> {
        const auto parsed = json_unsigned(value, field, "project settings");
        if (!parsed) return std::unexpected{parsed.error()};
        if (*parsed > std::numeric_limits<std::uint32_t>::max()) {
            return std::unexpected{make_error(ErrorCode::resource_limit,
                "project settings field '" + std::string{field} + "' exceeds uint32 range")};
        }
        destination = static_cast<std::uint32_t>(*parsed);
        return {};
    };
    const auto set_size = [&](const std::string_view field, std::size_t& destination) -> Result<void> {
        const auto parsed = json_size(value, field, "project settings");
        if (!parsed) return std::unexpected{parsed.error()};
        destination = *parsed;
        return {};
    };
    if (const auto parsed = set_u32("tab_columns", settings.tab_columns); !parsed) return std::unexpected{parsed.error()};
    if (const auto parsed = set_u32("algorithm_version", settings.algorithm_version); !parsed) return std::unexpected{parsed.error()};
    if (const auto parsed = set_size("max_pages", settings.max_pages); !parsed) return std::unexpected{parsed.error()};
    if (const auto parsed = set_size("max_input_bytes", settings.max_input_bytes); !parsed) return std::unexpected{parsed.error()};
    if (const auto parsed = set_size("max_glyphs", settings.max_glyphs); !parsed) return std::unexpected{parsed.error()};
    if (const auto parsed = set_size("max_tokens", settings.max_tokens); !parsed) return std::unexpected{parsed.error()};
    const auto seed_string = json_string(value, "seed", "project settings");
    if (!seed_string) return std::unexpected{seed_string.error()};
    const auto seed = decimal_string_u64(*seed_string, "project settings seed");
    if (!seed) return std::unexpected{seed.error()};
    settings.seed = *seed;
    if (settings.algorithm_version == 1U) {
        settings.algorithm_version = engine::kGenerationAlgorithmVersion;
    }
    if (const auto valid = engine::validate_generation_settings(settings); !valid) {
        return std::unexpected{make_error(ErrorCode::invalid_argument,
            "project generation settings are invalid: " + valid.error().message)};
    }
    return settings;
}

[[nodiscard]] Result<void> validate_snapshot_metadata(const ProjectSnapshot& snapshot,
                                                      const ProjectLimits& limits)
{
    if (!valid_uuid(snapshot.project_id) || snapshot.revision == 0U) {
        return std::unexpected{make_error(ErrorCode::invalid_argument,
            "project ID must be a UUID and revision must be positive")};
    }
    if (snapshot.source_text.size() > limits.max_source_text_bytes) {
        return std::unexpected{make_error(ErrorCode::resource_limit,
            "project source text exceeds configured byte limit")};
    }
    if (!unicode::decode_utf8(snapshot.source_text)) {
        return std::unexpected{make_error(ErrorCode::invalid_utf8, "project source text is not valid UTF-8")};
    }
    if (const auto valid = engine::validate_generation_settings(snapshot.settings); !valid) {
        return std::unexpected{valid.error()};
    }
    if (const auto valid = validate_document_appearance(snapshot.appearance); !valid) {
        return std::unexpected{valid.error()};
    }
    if (!snapshot.profile) {
        return std::unexpected{make_error(ErrorCode::invalid_profile, "project snapshot has no embedded profile")};
    }
    if (snapshot.settings.cursive_preset_id &&
        std::ranges::find(snapshot.profile->presets, *snapshot.settings.cursive_preset_id,
                          &profile::CursivePreset::id) == snapshot.profile->presets.end()) {
        return std::unexpected{make_error(ErrorCode::invalid_profile,
            "project generation settings select a missing cursive preset")};
    }
    const std::string_view scene_profile_hash = snapshot.generation_profile_content_hash.empty()
        ? std::string_view{snapshot.profile->content_hash}
        : std::string_view{snapshot.generation_profile_content_hash};
    if (!valid_sha256(scene_profile_hash)) {
        return std::unexpected{make_error(ErrorCode::invalid_profile,
            "project profile reference has no lowercase SHA-256 content hash")};
    }
    if (!snapshot.generation.scene || snapshot.generation.scene->profile_id != snapshot.profile->id ||
        snapshot.generation.scene->profile_content_hash != scene_profile_hash ||
        (snapshot.generation.scene->algorithm_version != 1U &&
         snapshot.generation.scene->algorithm_version != engine::kGenerationAlgorithmVersion)) {
        return std::unexpected{make_error(ErrorCode::invalid_argument,
            "project profile identity or frozen scene algorithm version is invalid")};
    }
    return {};
}

[[nodiscard]] SceneJsonLimits scene_limits(const ProjectLimits& limits)
{
    return SceneJsonLimits{
        .max_json_bytes = limits.max_json_bytes,
        .max_json_depth = limits.max_json_depth,
        .max_source_text_bytes = limits.max_source_text_bytes,
        .max_pages = limits.max_pages,
        .max_scene_items = limits.max_scene_items,
        .max_path_commands = limits.max_path_commands,
        .max_coordinate_abs = limits.max_coordinate_abs,
    };
}

[[nodiscard]] io::LoadLimits profile_limits(const ProjectLimits& limits)
{
    io::LoadLimits result = limits.profile;
    result.max_compressed_archive_bytes = limits.archive.max_compressed_bytes;
    result.max_expanded_bytes = limits.archive.max_expanded_bytes;
    result.max_entries = limits.archive.max_entries;
    result.max_entry_bytes = limits.archive.max_entry_bytes;
    result.max_json_depth = limits.max_json_depth;
    return result;
}

[[nodiscard]] Result<void> validate_project_entries(const std::vector<ArchiveEntry>& entries)
{
    for (const auto& entry : entries) {
        if (entry.name == kManifestName || entry.name == kProjectName || entry.name == kSceneName ||
            entry.name.starts_with(kProfilePrefix)) {
            if (entry.name == kProfilePrefix) {
                return std::unexpected{make_error(ErrorCode::invalid_archive,
                    "project profile prefix must contain archive members")};
            }
            continue;
        }
        return std::unexpected{make_error(ErrorCode::unsupported_feature,
            "project contains an unsupported archive member '" + entry.name + "'")};
    }
    return {};
}

} // namespace

Result<void> save_project(const ProjectSnapshot& snapshot,
                          const std::filesystem::path& path,
                          const ProjectSaveLimits& limits)
{
    try {
        if (const auto valid = validate_snapshot_metadata(snapshot, limits); !valid) {
            return valid;
        }
        const auto profile_entries = io::serialize_profile_snapshot(*snapshot.profile, profile_limits(limits));
        if (!profile_entries) {
            return std::unexpected{profile_entries.error()};
        }
        const auto encoded_scene = serialize_scene_json(snapshot.generation, scene_limits(limits));
        if (!encoded_scene) {
            return std::unexpected{encoded_scene.error()};
        }
        const auto encoded_settings = settings_json(snapshot.settings);
        if (!encoded_settings) {
            return std::unexpected{encoded_settings.error()};
        }

        const Json project_json{
            {"source_text", snapshot.source_text},
            {"settings", *encoded_settings},
            {"appearance", appearance_json(snapshot.appearance)},
            {"profile", Json{{"id", snapshot.profile->id},
                              {"content_hash", snapshot.generation_profile_content_hash.empty()
                                  ? snapshot.profile->content_hash
                                  : snapshot.generation_profile_content_hash}}},
        };
        const std::string project_text = project_json.dump();
        if (project_text.size() > limits.max_json_bytes) {
            return std::unexpected{make_error(ErrorCode::resource_limit,
                "serialized project metadata exceeds configured JSON byte limit")};
        }

        std::vector<ArchiveEntry> entries;
        entries.reserve(profile_entries->size() + 3U);
        entries.push_back(ArchiveEntry{std::string{kProjectName}, string_to_bytes(project_text)});
        entries.push_back(ArchiveEntry{std::string{kSceneName}, string_to_bytes(*encoded_scene)});
        for (const auto& profile_entry : *profile_entries) {
            entries.push_back(ArchiveEntry{std::string{kProfilePrefix} + profile_entry.name, profile_entry.bytes});
        }
        std::ranges::sort(entries, {}, &ArchiveEntry::name);

        Json entry_hashes = Json::object();
        for (const auto& entry : entries) {
            const auto digest = sha256_hex(entry.bytes);
            if (!digest) return std::unexpected{digest.error()};
            entry_hashes[entry.name] = *digest;
        }
        const Json manifest{
            {"format", "hwproject"},
            {"format_version", 2},
            {"project_id", snapshot.project_id},
            {"revision", snapshot.revision},
            {"entry_hashes", std::move(entry_hashes)},
        };
        const std::string manifest_text = manifest.dump();
        if (manifest_text.size() > limits.max_json_bytes) {
            return std::unexpected{make_error(ErrorCode::resource_limit,
                "serialized project manifest exceeds configured JSON byte limit")};
        }
        entries.insert(entries.begin(), ArchiveEntry{std::string{kManifestName}, string_to_bytes(manifest_text)});
        if (const auto valid = validate_project_entries(entries); !valid) {
            return valid;
        }
        return io::write_zip_archive_atomically(path, entries, limits.archive);
    } catch (const std::bad_alloc&) {
        return std::unexpected{make_error(ErrorCode::resource_limit, "not enough memory to save project snapshot")};
    } catch (const Json::exception& exception) {
        return std::unexpected{make_error(ErrorCode::parse_error,
            std::string{"cannot encode project JSON: "} + exception.what())};
    }
}

Result<void> save_project_with_backup(const ProjectSnapshot& snapshot,
                                      const std::filesystem::path& path,
                                      const ProjectSaveLimits& limits)
{
    try {
        const auto project_exists = is_regular_file_or_absent(path, "project save target");
        if (!project_exists) return std::unexpected{project_exists.error()};
        if (!*project_exists) {
            return save_project(snapshot, path, limits);
        }

        const auto project_bytes = io::read_regular_file_bounded(
            path, limits.archive.max_compressed_bytes);
        if (!project_bytes) return std::unexpected{project_bytes.error()};

        std::filesystem::path backup_path = path;
        backup_path += ".bak";
        const auto backup_exists = is_regular_file_or_absent(backup_path, "project backup destination");
        if (!backup_exists) return std::unexpected{backup_exists.error()};
        std::vector<std::byte> previous_backup_bytes;
        if (*backup_exists) {
            const auto bytes = io::read_regular_file_bounded(
                backup_path, limits.archive.max_compressed_bytes);
            if (!bytes) return std::unexpected{bytes.error()};
            previous_backup_bytes = *bytes;
        }

        auto staging = make_staging_directory(path);
        if (!staging) return std::unexpected{staging.error()};
        const auto staged_backup = staging->path() / "previous-project.bak";
        const auto staged_old_backup = staging->path() / "prior-backup.bak";
        const auto staged_project = staging->path() / "replacement.hwproject";
        const auto copied = io::write_bytes_atomically(
            staged_backup, *project_bytes, limits.archive.max_compressed_bytes);
        if (!copied) return copied;
        if (*backup_exists) {
            const auto rollback_copy = io::write_bytes_atomically(
                staged_old_backup, previous_backup_bytes, limits.archive.max_compressed_bytes);
            if (!rollback_copy) return rollback_copy;
        }

        // The backup copy is fully staged before the project writer runs. Both
        // files stay in the private staging directory until the save is ready.
        const auto staged_save = save_project(snapshot, staged_project, limits);
        if (!staged_save) return staged_save;

        if (const auto unchanged = verify_file_state(
                path, true, *project_bytes, limits.archive.max_compressed_bytes,
                "project save target"); !unchanged) {
            return unchanged;
        }
        if (const auto unchanged = verify_file_state(
                backup_path, *backup_exists, previous_backup_bytes,
                limits.archive.max_compressed_bytes, "project backup destination"); !unchanged) {
            return unchanged;
        }

        const auto published_backup = io::replace_file_atomically(staged_backup, backup_path);
        if (!published_backup) return published_backup;
        const auto published_project = io::replace_file_atomically(staged_project, path);
        if (!published_project) {
            if (*backup_exists) {
                const auto restored_backup = io::replace_file_atomically(staged_old_backup, backup_path);
                if (!restored_backup) {
                    staging->preserve();
                    return std::unexpected{make_error(ErrorCode::io_error,
                        published_project.error().message + "; the prior backup could not be restored "
                        "and was retained in " + staging->path().string() + ": " +
                        restored_backup.error().message)};
                }
            } else {
                std::error_code remove_error;
                static_cast<void>(std::filesystem::remove(backup_path, remove_error));
                if (remove_error) {
                    return std::unexpected{make_error(ErrorCode::io_error,
                        published_project.error().message + "; the duplicate backup could not be removed: " +
                        remove_error.message())};
                }
            }
            return published_project;
        }
        return {};
    } catch (const std::bad_alloc&) {
        return std::unexpected{make_error(ErrorCode::resource_limit,
            "not enough memory to save project with backup")};
    } catch (const std::filesystem::filesystem_error& exception) {
        return std::unexpected{make_error(ErrorCode::io_error,
            std::string{"filesystem error while saving project with backup: "} + exception.what())};
    }
}

Result<ProjectSnapshot> load_project(const std::filesystem::path& path,
                                    const ProjectLoadLimits& limits)
{
    try {
        auto archive = io::read_zip_archive(path, limits.archive);
        if (!archive) {
            return std::unexpected{archive.error()};
        }
        if (const auto valid = validate_project_entries(*archive); !valid) {
            return std::unexpected{valid.error()};
        }

        std::map<std::string, const ArchiveEntry*, std::less<>> by_name;
        for (const auto& entry : *archive) {
            if (!by_name.emplace(entry.name, &entry).second) {
                return std::unexpected{make_error(ErrorCode::invalid_archive,
                    "project contains duplicate archive entry names")};
            }
        }
        const auto manifest_entry = by_name.find(kManifestName);
        const auto project_entry = by_name.find(kProjectName);
        const auto scene_entry = by_name.find(kSceneName);
        if (manifest_entry == by_name.end() || project_entry == by_name.end() || scene_entry == by_name.end()) {
            return std::unexpected{make_error(ErrorCode::invalid_archive,
                "project is missing manifest.json, project.json, or scene.json")};
        }
        auto manifest_text = bytes_to_string(manifest_entry->second->bytes);
        if (!manifest_text) return std::unexpected{manifest_text.error()};
        auto manifest_result = parse_bounded_json(*manifest_text, limits.max_json_bytes,
                                                  limits.max_json_depth, kManifestName);
        if (!manifest_result) return std::unexpected{manifest_result.error()};
        const Json& manifest = *manifest_result;
        if (const auto fields = require_fields(manifest,
                {"format", "format_version", "project_id", "revision", "entry_hashes"},
                {"format", "format_version", "project_id", "revision", "entry_hashes"},
                "project manifest"); !fields) {
            return std::unexpected{fields.error()};
        }
        const auto format = json_string(manifest, "format", "project manifest");
        const auto version = json_unsigned(manifest, "format_version", "project manifest");
        const auto project_id = json_string(manifest, "project_id", "project manifest");
        const auto revision = json_unsigned(manifest, "revision", "project manifest");
        if (!format || !version || !project_id || !revision) {
            return std::unexpected{!format ? format.error() : (!version ? version.error() :
                (!project_id ? project_id.error() : revision.error()))};
        }
        if (*format != "hwproject") {
            return std::unexpected{make_error(ErrorCode::parse_error, "project manifest format must be 'hwproject'")};
        }
        if (*version != 1U && *version != 2U) {
            return std::unexpected{make_error(ErrorCode::unsupported_feature, "unsupported hwproject format version")};
        }
        if (!valid_uuid(*project_id) || *revision == 0U) {
            return std::unexpected{make_error(ErrorCode::invalid_archive,
                "project manifest ID or revision is invalid")};
        }
        const Json& hashes = manifest["entry_hashes"];
        if (!hashes.is_object()) {
            return std::unexpected{make_error(ErrorCode::parse_error,
                "project manifest entry_hashes must be an object")};
        }
        if (hashes.size() + 1U != by_name.size()) {
            return std::unexpected{make_error(ErrorCode::invalid_archive,
                "project manifest must hash every archive member except itself")};
        }
        for (const auto& [name, entry] : by_name) {
            if (name == kManifestName) continue;
            if (!hashes.contains(name) || !hashes[name].is_string()) {
                return std::unexpected{make_error(ErrorCode::invalid_archive,
                    "project manifest has no digest for archive member '" + name + "'")};
            }
            const std::string expected = hashes[name].get<std::string>();
            if (!valid_sha256(expected)) {
                return std::unexpected{make_error(ErrorCode::parse_error,
                    "project manifest has an invalid SHA-256 digest for '" + name + "'")};
            }
            const auto actual = sha256_hex(entry->bytes);
            if (!actual) return std::unexpected{actual.error()};
            if (*actual != expected) {
                return std::unexpected{make_error(ErrorCode::hash_mismatch,
                    "project archive digest mismatch for '" + name + "'")};
            }
        }
        for (auto iterator = hashes.begin(); iterator != hashes.end(); ++iterator) {
            if (!by_name.contains(iterator.key())) {
                return std::unexpected{make_error(ErrorCode::invalid_archive,
                    "project manifest hashes an archive member that is absent: '" + iterator.key() + "'")};
            }
        }

        auto project_text = bytes_to_string(project_entry->second->bytes);
        if (!project_text) return std::unexpected{project_text.error()};
        auto project_result = parse_bounded_json(*project_text, limits.max_json_bytes,
                                                 limits.max_json_depth, kProjectName);
        if (!project_result) return std::unexpected{project_result.error()};
        const Json& project_json = *project_result;
        const auto project_fields = *version == 1U
            ? require_fields(project_json, {"source_text", "settings", "profile"},
                {"source_text", "settings", "profile"}, "project metadata")
            : require_fields(project_json, {"source_text", "settings", "appearance", "profile"},
                {"source_text", "settings", "appearance", "profile"}, "project metadata");
        if (!project_fields) {
            return std::unexpected{project_fields.error()};
        }
        const auto source_text = json_string(project_json, "source_text", "project metadata");
        if (!source_text) return std::unexpected{source_text.error()};
        if (source_text->size() > limits.max_source_text_bytes) {
            return std::unexpected{make_error(ErrorCode::resource_limit,
                "project source text exceeds configured byte limit")};
        }
        if (!unicode::decode_utf8(*source_text)) {
            return std::unexpected{make_error(ErrorCode::invalid_utf8, "project source text is not valid UTF-8")};
        }
        auto settings = parse_settings(project_json["settings"]);
        if (!settings) return std::unexpected{settings.error()};
        DocumentAppearance appearance;
        if (*version == 2U) {
            auto parsed_appearance = parse_appearance(project_json["appearance"]);
            if (!parsed_appearance) return std::unexpected{parsed_appearance.error()};
            appearance = std::move(*parsed_appearance);
        }
        const Json& project_profile = project_json["profile"];
        if (const auto fields = require_fields(project_profile, {"id", "content_hash"},
                {"id", "content_hash"}, "project profile reference"); !fields) {
            return std::unexpected{fields.error()};
        }
        const auto profile_id = json_string(project_profile, "id", "project profile reference");
        const auto profile_hash = json_string(project_profile, "content_hash", "project profile reference");
        if (!profile_id || !profile_hash) {
            return std::unexpected{!profile_id ? profile_id.error() : profile_hash.error()};
        }
        if (!valid_uuid(*profile_id) || !valid_sha256(*profile_hash)) {
            return std::unexpected{make_error(ErrorCode::invalid_profile,
                "project profile reference has an invalid ID or content hash")};
        }

        std::vector<ArchiveEntry> profile_entries;
        for (const auto& entry : *archive) {
            if (!entry.name.starts_with(kProfilePrefix)) continue;
            const std::string relative_name = entry.name.substr(kProfilePrefix.size());
            if (relative_name.empty()) {
                return std::unexpected{make_error(ErrorCode::invalid_archive,
                    "project profile prefix contains an empty member name")};
            }
            profile_entries.push_back(ArchiveEntry{relative_name, entry.bytes});
        }
        auto embedded_profile = io::load_profile_entries(profile_entries, profile_limits(limits));
        if (!embedded_profile) return std::unexpected{embedded_profile.error()};
        if ((*embedded_profile)->id != *profile_id) {
            return std::unexpected{make_error(ErrorCode::invalid_profile,
                "embedded profile ID does not match project metadata")};
        }
        if (settings->cursive_preset_id &&
            std::ranges::find((*embedded_profile)->presets, *settings->cursive_preset_id,
                              &profile::CursivePreset::id) == (*embedded_profile)->presets.end()) {
            return std::unexpected{make_error(ErrorCode::invalid_profile,
                "project settings select a cursive preset missing from the embedded profile")};
        }

        auto scene_text = bytes_to_string(scene_entry->second->bytes);
        if (!scene_text) return std::unexpected{scene_text.error()};
        auto generation = parse_scene_json(*scene_text, scene_limits(limits));
        if (!generation) return std::unexpected{generation.error()};
        if (generation->scene->profile_id != *profile_id ||
            generation->scene->profile_content_hash != *profile_hash) {
            return std::unexpected{make_error(ErrorCode::invalid_archive,
                "frozen scene does not match project profile identity")};
        }
        ProjectSnapshot snapshot{*project_id, *revision, *source_text, *settings,
                                 *embedded_profile, std::move(*generation), *profile_hash,
                                 std::move(appearance)};
        return snapshot;
    } catch (const std::bad_alloc&) {
        return std::unexpected{make_error(ErrorCode::resource_limit, "not enough memory to load project snapshot")};
    } catch (const Json::exception& exception) {
        return std::unexpected{make_error(ErrorCode::parse_error,
            std::string{"invalid project JSON value: "} + exception.what())};
    }
}

} // namespace hw::application
