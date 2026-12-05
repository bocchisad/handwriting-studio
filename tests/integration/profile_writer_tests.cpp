#include "hw/io/profile_loader.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <memory>
#include <map>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

using hw::domain::ErrorCode;
using hw::io::ArchiveEntry;
using hw::io::LoadLimits;
using hw::profile::ProfileSnapshot;

class TemporaryDirectory {
public:
    TemporaryDirectory()
    {
        static std::atomic<unsigned long long> serial{};
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        path_ = std::filesystem::temp_directory_path() /
                ("hw-profile-writer-" + std::to_string(stamp) + "-" +
                 std::to_string(serial.fetch_add(1U)));
        std::filesystem::create_directories(path_);
    }

    ~TemporaryDirectory()
    {
        std::error_code ignored;
        std::filesystem::remove_all(path_, ignored);
    }

    [[nodiscard]] const std::filesystem::path& path() const noexcept { return path_; }

private:
    std::filesystem::path path_;
};

[[nodiscard]] std::shared_ptr<const ProfileSnapshot> load_profile_fixture()
{
    const auto path = std::filesystem::path{HW_SOURCE_DIR} / "examples/synthetic-generation-profile";
    const auto loaded = hw::io::load_profile(path);
    if (!loaded) throw std::runtime_error(loaded.error().message);
    return *loaded;
}

[[nodiscard]] ProfileSnapshot revised_snapshot(const ProfileSnapshot& source)
{
    ProfileSnapshot revised = source;
    ++revised.revision;
    auto glyph = std::ranges::find(revised.glyphs, std::string{"a"}, &hw::profile::Glyph::key);
    if (glyph == revised.glyphs.end() || glyph->variants.empty()) {
        throw std::runtime_error("synthetic fixture has no editable 'a' variant");
    }
    glyph->variants.front().advance += 17.0;
    glyph->variants.front().baseline -= 9.0;
    return revised;
}

[[nodiscard]] std::vector<std::byte> read_bytes(const std::filesystem::path& path)
{
    std::ifstream stream{path, std::ios::binary};
    if (!stream) throw std::runtime_error("could not read profile archive fixture");
    const std::vector<char> characters{std::istreambuf_iterator<char>{stream},
                                       std::istreambuf_iterator<char>{}};
    if (stream.bad()) throw std::runtime_error("failed while reading profile archive fixture");
    std::vector<std::byte> bytes;
    bytes.reserve(characters.size());
    for (const char character : characters) {
        bytes.push_back(static_cast<std::byte>(static_cast<unsigned char>(character)));
    }
    return bytes;
}

[[nodiscard]] std::map<std::string, std::vector<std::byte>> read_tree_bytes(
    const std::filesystem::path& root)
{
    std::map<std::string, std::vector<std::byte>> result;
    for (const auto& entry : std::filesystem::recursive_directory_iterator(root)) {
        if (entry.is_regular_file()) {
            result.emplace(std::filesystem::relative(entry.path(), root).generic_string(),
                           read_bytes(entry.path()));
        }
    }
    return result;
}

[[nodiscard]] ProfileSnapshot authored_v2_snapshot(const ProfileSnapshot& source)
{
    ProfileSnapshot result = source;
    result.presets.push_back(hw::profile::CursivePreset{
        .id = "gentle",
        .name = "Gentle",
        .min_scale = 0.96,
        .max_scale = 1.04,
        .min_shear = -0.04,
        .max_shear = 0.04,
        .min_tracking_em = -0.01,
        .max_tracking_em = 0.02,
        .max_join_correction_em = 0.08,
    });

    auto glyph_a = std::ranges::find(result.glyphs, std::string{"a"}, &hw::profile::Glyph::key);
    auto glyph_b = std::ranges::find(result.glyphs, std::string{"b"}, &hw::profile::Glyph::key);
    if (glyph_a == result.glyphs.end() || glyph_b == result.glyphs.end() ||
        glyph_a->variants.empty()) {
        throw std::runtime_error("synthetic fixture requires glyph keys 'a' and 'b'");
    }
    glyph_a->variants.front().anchors = hw::profile::JoinAnchors{
        .entry = hw::geometry::Point{40.0, 700.0},
        .exit = hw::geometry::Point{510.0, 700.0},
    };

    auto ligature_variant = glyph_a->variants.front();
    ligature_variant.id = "ab-001";
    ligature_variant.contexts.clear();
    ligature_variant.anchors = hw::profile::JoinAnchors{
        .entry = hw::geometry::Point{20.0, 700.0},
        .exit = hw::geometry::Point{980.0, 680.0},
    };
    result.ligatures.push_back(hw::profile::LigatureDefinition{
        .id = "ab",
        .sequence = {"a", "b"},
        .variants = {std::move(ligature_variant)},
    });
    return result;
}

[[nodiscard]] bool entries_equal(const std::vector<ArchiveEntry>& left,
                                 const std::vector<ArchiveEntry>& right)
{
    if (left.size() != right.size()) return false;
    for (std::size_t index = 0; index < left.size(); ++index) {
        if (left[index].name != right[index].name || left[index].bytes != right[index].bytes) return false;
    }
    return true;
}

TEST(ProfileWriterTests, SavesAndReopensCanonicalProfileRevisionWithNewContentHash)
{
    const auto base = load_profile_fixture();
    const auto candidate = revised_snapshot(*base);
    TemporaryDirectory temporary;
    const auto path = temporary.path() / "revision.hwprofile";

    const auto saved = hw::io::save_profile_snapshot_atomically(candidate, path);
    ASSERT_TRUE(saved) << saved.error().message;
    const auto reopened = hw::io::load_profile(path);
    ASSERT_TRUE(reopened) << reopened.error().message;

    EXPECT_EQ((*saved)->revision, base->revision + 1U);
    EXPECT_NE((*saved)->content_hash, base->content_hash);
    EXPECT_EQ((*reopened)->content_hash, (*saved)->content_hash);
    const auto expected_entries = hw::io::serialize_profile_snapshot(candidate);
    const auto actual_entries = hw::io::serialize_profile_snapshot(**reopened);
    ASSERT_TRUE(expected_entries) << expected_entries.error().message;
    ASSERT_TRUE(actual_entries) << actual_entries.error().message;
    EXPECT_TRUE(entries_equal(*expected_entries, *actual_entries));
}

TEST(ProfileWriterTests, InvalidGeometryIsRejectedBeforeCreatingDestination)
{
    auto candidate = revised_snapshot(*load_profile_fixture());
    auto glyph = std::ranges::find(candidate.glyphs, std::string{"a"}, &hw::profile::Glyph::key);
    ASSERT_NE(glyph, candidate.glyphs.end());
    glyph->variants.front().paths.front().path.commands = {hw::geometry::LineTo{{1.0, 2.0}}};
    TemporaryDirectory temporary;
    const auto path = temporary.path() / "invalid.hwprofile";

    const auto saved = hw::io::save_profile_snapshot_atomically(candidate, path);

    ASSERT_FALSE(saved);
    EXPECT_EQ(saved.error().code, ErrorCode::invalid_geometry);
    EXPECT_FALSE(std::filesystem::exists(path));
}

TEST(ProfileWriterTests, CompressedSizeFailurePreservesPreviousArchiveBytesAndRevision)
{
    const auto base = load_profile_fixture();
    TemporaryDirectory temporary;
    const auto path = temporary.path() / "preserve.hwprofile";
    ASSERT_TRUE(hw::io::save_profile_snapshot_atomically(*base, path));
    const auto original_bytes = read_bytes(path);
    const auto before = hw::io::load_profile(path);
    ASSERT_TRUE(before) << before.error().message;
    const auto candidate = revised_snapshot(*base);
    LoadLimits limits;
    limits.max_compressed_archive_bytes = 1U;

    const auto saved = hw::io::save_profile_snapshot_atomically(candidate, path, limits);

    ASSERT_FALSE(saved);
    EXPECT_EQ(saved.error().code, ErrorCode::resource_limit);
    EXPECT_EQ(read_bytes(path), original_bytes);
    const auto reopened = hw::io::load_profile(path);
    ASSERT_TRUE(reopened) << reopened.error().message;
    EXPECT_EQ((*reopened)->revision, (*before)->revision);
    EXPECT_EQ((*reopened)->content_hash, (*before)->content_hash);
}

TEST(ProfileWriterTests, ExpandedSizeLimitRejectsBeforeCreatingDestination)
{
    const auto base = load_profile_fixture();
    TemporaryDirectory temporary;
    const auto path = temporary.path() / "over-limit.hwprofile";
    LoadLimits limits;
    limits.max_expanded_bytes = 1U;

    const auto saved = hw::io::save_profile_snapshot_atomically(*base, path, limits);

    ASSERT_FALSE(saved);
    EXPECT_EQ(saved.error().code, ErrorCode::resource_limit);
    EXPECT_FALSE(std::filesystem::exists(path));
}

TEST(ProfileWriterTests, SavesAndLoadsUnicodeArchivePaths)
{
    const auto base = load_profile_fixture();
    TemporaryDirectory temporary;
    const auto path = temporary.path() / std::filesystem::path{u8"Профиль пользователя.hwprofile"};

    const auto saved = hw::io::save_profile_snapshot_atomically(*base, path);
    ASSERT_TRUE(saved) << saved.error().message;
    const auto reopened = hw::io::load_profile(path);

    ASSERT_TRUE(reopened) << reopened.error().message;
    EXPECT_EQ((*reopened)->id, base->id);
    EXPECT_EQ((*reopened)->revision, base->revision);
    EXPECT_EQ((*reopened)->content_hash, (*saved)->content_hash);
}

TEST(ProfileWriterTests, WritesCanonicalV2AnchorsLigaturesAndPresetsWithoutMutatingSource)
{
    const auto source_directory = std::filesystem::path{HW_SOURCE_DIR} /
                                  "examples/synthetic-generation-profile";
    const auto original_source_bytes = read_tree_bytes(source_directory);
    const auto candidate = authored_v2_snapshot(*load_profile_fixture());
    TemporaryDirectory temporary;
    const auto path = temporary.path() / "cursive.hwprofile";

    const auto saved = hw::io::save_profile_snapshot_atomically(candidate, path);

    ASSERT_TRUE(saved) << saved.error().message;
    const auto reopened = hw::io::load_profile(path);
    ASSERT_TRUE(reopened) << reopened.error().message;
    ASSERT_EQ((*reopened)->presets.size(), 1U);
    EXPECT_EQ((*reopened)->presets.front().id, "gentle");
    ASSERT_EQ((*reopened)->ligatures.size(), 1U);
    EXPECT_EQ((*reopened)->ligatures.front().id, "ab");
    EXPECT_EQ((*reopened)->ligatures.front().sequence, (std::vector<std::string>{"a", "b"}));
    ASSERT_TRUE((*reopened)->ligatures.front().variants.front().anchors.has_value());
    const auto glyph_a = std::ranges::find((*reopened)->glyphs, std::string{"a"},
                                          &hw::profile::Glyph::key);
    ASSERT_NE(glyph_a, (*reopened)->glyphs.end());
    ASSERT_TRUE(glyph_a->variants.front().anchors.has_value());

    const auto expected_entries = hw::io::serialize_profile_snapshot(candidate);
    const auto actual_entries = hw::io::serialize_profile_snapshot(**reopened);
    ASSERT_TRUE(expected_entries) << expected_entries.error().message;
    ASSERT_TRUE(actual_entries) << actual_entries.error().message;
    EXPECT_TRUE(entries_equal(*expected_entries, *actual_entries));
    const auto manifest = std::ranges::find(*expected_entries, std::string{"manifest.json"},
                                            &ArchiveEntry::name);
    ASSERT_NE(manifest, expected_entries->end());
    const std::string manifest_text{reinterpret_cast<const char*>(manifest->bytes.data()),
                                    manifest->bytes.size()};
    EXPECT_NE(manifest_text.find("\"format_version\":2"), std::string::npos);
    EXPECT_NE(std::ranges::find(*expected_entries, std::string{"ligatures/ab/001.svg"},
                                &ArchiveEntry::name), expected_entries->end());
    EXPECT_EQ(read_tree_bytes(source_directory), original_source_bytes);
}

TEST(ProfileWriterTests, LoadsAndWritesTheSyntheticM6CursiveFixture)
{
    const auto source_directory = std::filesystem::path{HW_SOURCE_DIR} / "examples/m6-cursive-profile";
    const auto original_source_bytes = read_tree_bytes(source_directory);
    const auto loaded = hw::io::load_profile(source_directory);
    ASSERT_TRUE(loaded) << loaded.error().message;
    TemporaryDirectory temporary;
    const auto path = temporary.path() / "m6-roundtrip.hwprofile";

    const auto saved = hw::io::save_profile_snapshot_atomically(**loaded, path);

    ASSERT_TRUE(saved) << saved.error().message;
    const auto reopened = hw::io::load_profile(path);
    ASSERT_TRUE(reopened) << reopened.error().message;
    EXPECT_EQ((*reopened)->presets.size(), 2U);
    EXPECT_EQ((*reopened)->ligatures.size(), 1U);
    EXPECT_EQ((*reopened)->ligatures.front().sequence, (std::vector<std::string>{"a", "b"}));
    const auto expected_entries = hw::io::serialize_profile_snapshot(**loaded);
    const auto actual_entries = hw::io::serialize_profile_snapshot(**reopened);
    ASSERT_TRUE(expected_entries) << expected_entries.error().message;
    ASSERT_TRUE(actual_entries) << actual_entries.error().message;
    EXPECT_TRUE(entries_equal(*expected_entries, *actual_entries));
    EXPECT_EQ(read_tree_bytes(source_directory), original_source_bytes);
}

} // namespace
