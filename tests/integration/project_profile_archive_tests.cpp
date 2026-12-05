#include "hw/io/archive.hpp"
#include "hw/io/profile_loader.hpp"
#include "io/archive_test_hooks.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <type_traits>
#include <vector>

namespace {

using hw::domain::ErrorCode;
using hw::io::ArchiveEntry;

[[nodiscard]] bool same_command(const hw::geometry::PathCommand& first,
                                const hw::geometry::PathCommand& second)
{
    if (first.index() != second.index()) {
        return false;
    }
    return std::visit([](const auto& left, const auto& right) {
        using Left = std::decay_t<decltype(left)>;
        using Right = std::decay_t<decltype(right)>;
        if constexpr (!std::is_same_v<Left, Right>) {
            return false;
        } else if constexpr (std::is_same_v<Left, hw::geometry::MoveTo> ||
                             std::is_same_v<Left, hw::geometry::LineTo>) {
            return left.point == right.point;
        } else if constexpr (std::is_same_v<Left, hw::geometry::QuadraticTo>) {
            return left.control == right.control && left.point == right.point;
        } else if constexpr (std::is_same_v<Left, hw::geometry::CubicTo>) {
            return left.control1 == right.control1 && left.control2 == right.control2 &&
                   left.point == right.point;
        } else {
            return true;
        }
    }, first, second);
}
[[nodiscard]] std::filesystem::path sample_profile_path()
{
    return std::filesystem::path{HW_SOURCE_DIR} / "examples/profile";
}

class TemporaryDirectory final {
  public:
    TemporaryDirectory() {
        static std::atomic<unsigned long long> serial{};
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        path_ =
            std::filesystem::temp_directory_path() / ("hw-archive-race-" + std::to_string(stamp) +
                                                      "-" + std::to_string(serial.fetch_add(1U)));
        std::filesystem::create_directories(path_);
    }

    ~TemporaryDirectory() {
        std::error_code ignored;
        std::filesystem::remove_all(path_, ignored);
    }

    [[nodiscard]] const std::filesystem::path &path() const noexcept {
        return path_;
    }

  private:
    std::filesystem::path path_;
};

struct SymlinkSwap final {
    std::filesystem::path victim;
    std::filesystem::path displaced_staging_file;
    std::error_code error;
};

void swap_staging_path_for_symlink(const std::filesystem::path &staging_path,
                                   void *const user_data) {
    auto &swap = *static_cast<SymlinkSwap *>(user_data);
    std::filesystem::rename(staging_path, swap.displaced_staging_file, swap.error);
    if (!swap.error) {
        std::filesystem::create_symlink(swap.victim, staging_path, swap.error);
    }
}

[[nodiscard]] std::string file_contents(const std::filesystem::path &path) {
    std::ifstream input{path, std::ios::binary};
    return {std::istreambuf_iterator<char>{input}, std::istreambuf_iterator<char>{}};
}

TEST(ProjectProfileArchiveTests, CanonicalProfileArchiveRoundTripsMetadataAndGeometry)
{
    const auto source = hw::io::load_profile(sample_profile_path());
    ASSERT_TRUE(source) << source.error().message;

    const auto entries = hw::io::serialize_profile_snapshot(**source);
    ASSERT_TRUE(entries) << entries.error().message;
    const auto loaded = hw::io::load_profile_entries(*entries);
    ASSERT_TRUE(loaded) << loaded.error().message;

    const auto& profile = **loaded;
    EXPECT_EQ(profile.id, "eaa57f06-0580-4b48-953d-fc6d12ba0001");
    EXPECT_EQ(profile.name, "Synthetic example");
    EXPECT_EQ(profile.revision, 1U);
    EXPECT_EQ(profile.languages, (std::vector<std::string>{"ru"}));
    ASSERT_EQ(profile.glyphs.size(), 1U);
    EXPECT_EQ(profile.glyphs[0].key, "а");
    ASSERT_EQ(profile.glyphs[0].variants.size(), 2U);
    EXPECT_EQ(profile.glyphs[0].variants[0].id, "001");
    EXPECT_EQ(profile.glyphs[0].variants[0].kind, hw::profile::GlyphKind::stroke);
    EXPECT_DOUBLE_EQ(profile.glyphs[0].variants[0].advance, 530.0);
    EXPECT_DOUBLE_EQ(profile.glyphs[0].variants[0].baseline, 800.0);
    EXPECT_DOUBLE_EQ(profile.glyphs[0].variants[0].weight, 1.0);
    EXPECT_TRUE(profile.glyphs[0].variants[0].contexts.empty());
    ASSERT_EQ(profile.glyphs[0].variants[0].paths.size(), 1U);
    const auto& path = profile.glyphs[0].variants[0].paths[0];
    const auto& source_path = (*source)->glyphs[0].variants[0].paths[0];
    ASSERT_EQ(path.path.commands.size(), source_path.path.commands.size());
    for (std::size_t index = 0; index < path.path.commands.size(); ++index) {
        EXPECT_TRUE(same_command(path.path.commands[index], source_path.path.commands[index]))
            << "path command " << index << " changed in the canonical archive round-trip";
    }
    ASSERT_TRUE(path.paint.stroke.has_value());
    EXPECT_EQ(path.paint.stroke->color, (hw::geometry::Color{35, 69, 142, 255}));
    EXPECT_DOUBLE_EQ(path.paint.stroke->width, 30.0);
    EXPECT_EQ(path.paint.stroke->line_cap, hw::geometry::StrokeLineCap::round);
    EXPECT_EQ(path.paint.stroke->line_join, hw::geometry::StrokeLineJoin::round);
    ASSERT_TRUE(std::holds_alternative<hw::geometry::MoveTo>(path.path.commands[0]));
    const auto start = std::get<hw::geometry::MoveTo>(path.path.commands[0]).point;
    EXPECT_DOUBLE_EQ(start.x, 390.0);
    EXPECT_DOUBLE_EQ(start.y, 380.0);
    EXPECT_FALSE(profile.content_hash.empty());
}

TEST(ProjectProfileArchiveTests, RejectsUnsafeMemberNamesBeforeLoadingProfile)
{
    std::vector<ArchiveEntry> entries{{"../escape.svg", {std::byte{'x'}}}};

    const auto loaded = hw::io::load_profile_entries(entries);

    ASSERT_FALSE(loaded);
    EXPECT_EQ(loaded.error().code, ErrorCode::invalid_archive);
}

TEST(ProjectProfileArchiveTests, RejectsNonCanonicalMemberNamesWhenWritingArchive)
{
    const std::vector<ArchiveEntry> entries{{"profile/e\xCC\x81.json", {std::byte{'x'}}}};
    const auto path = std::filesystem::temp_directory_path() / "m4-noncanonical-member.hwproject";
    std::error_code ignored;
    std::filesystem::remove(path, ignored);

    const auto saved = hw::io::write_zip_archive_atomically(path, entries);

    ASSERT_FALSE(saved);
    EXPECT_EQ(saved.error().code, ErrorCode::invalid_archive);
    EXPECT_FALSE(std::filesystem::exists(path));
}

TEST(ProjectProfileArchiveTests, RejectsNonCanonicalProfileGlyphKeysWhenSerializing)
{
    const auto source = hw::io::load_profile(sample_profile_path());
    ASSERT_TRUE(source) << source.error().message;
    auto snapshot = **source;
    snapshot.glyphs[0].key = "a\xCC\x88";

    const auto serialized = hw::io::serialize_profile_snapshot(snapshot);

    ASSERT_FALSE(serialized);
    EXPECT_EQ(serialized.error().code, ErrorCode::invalid_profile);
}

TEST(ProjectProfileArchiveTests, RejectsProfileMemberWhoseDeclaredDigestDoesNotMatch)
{
    const auto source = hw::io::load_profile(sample_profile_path());
    ASSERT_TRUE(source) << source.error().message;
    auto entries = hw::io::serialize_profile_snapshot(**source);
    ASSERT_TRUE(entries) << entries.error().message;
    auto svg = std::ranges::find(*entries, "glyphs/U+0430/001.svg", &ArchiveEntry::name);
    ASSERT_NE(svg, entries->end());
    ASSERT_FALSE(svg->bytes.empty());
    svg->bytes[0] = std::byte{'!'};

    const auto loaded = hw::io::load_profile_entries(*entries);

    ASSERT_FALSE(loaded);
    EXPECT_EQ(loaded.error().code, ErrorCode::hash_mismatch);
}

TEST(ProjectProfileArchiveTests, ZipArchiveWriterAndReaderPreserveSafeMembers)
{
    const std::vector<ArchiveEntry> entries{{"manifest.json", {std::byte{'{'} , std::byte{'}'}}}};
    const auto destination = std::filesystem::temp_directory_path() / "m4-profile-archive-roundtrip.hwprofile";

    const auto saved = hw::io::write_zip_archive_atomically(destination, entries);
    ASSERT_TRUE(saved) << saved.error().message;
    const auto loaded = hw::io::read_zip_archive(destination);
    std::error_code ignored;
    std::filesystem::remove(destination, ignored);

    ASSERT_TRUE(loaded) << loaded.error().message;
    ASSERT_EQ(loaded->size(), 1U);
    EXPECT_EQ((*loaded)[0].name, "manifest.json");
    EXPECT_EQ((*loaded)[0].bytes, entries[0].bytes);
}

TEST(ProjectProfileArchiveTests, FailedBoundedArchiveWriteLeavesExistingFileUnchanged)
{
    const auto destination = std::filesystem::temp_directory_path() / "m4-profile-archive-preserve.hwprofile";
    const std::vector<ArchiveEntry> original{{"manifest.json", {std::byte{'o'}, std::byte{'k'}}}};
    const std::vector<ArchiveEntry> replacement{{"manifest.json", std::vector<std::byte>(2048U, std::byte{'x'})}};
    ASSERT_TRUE(hw::io::write_zip_archive_atomically(destination, original));
    const auto before = hw::io::read_zip_archive(destination);
    ASSERT_TRUE(before);

    hw::io::ArchiveLimits limits;
    limits.max_compressed_bytes = 1U;
    const auto saved = hw::io::write_zip_archive_atomically(destination, replacement, limits);
    const auto after = hw::io::read_zip_archive(destination);
    std::error_code ignored;
    std::filesystem::remove(destination, ignored);

    ASSERT_FALSE(saved);
    ASSERT_TRUE(after) << after.error().message;
    ASSERT_EQ(after->size(), 1U);
    EXPECT_EQ((*after)[0].bytes, (*before)[0].bytes);
}

TEST(ProjectProfileArchiveTests, AtomicByteWriterDoesNotFollowReplacedStagingSymlink) {
    TemporaryDirectory temporary;
    const auto destination = temporary.path() / "output.bin";
    const auto victim = temporary.path() / "victim.bin";
    const auto displaced = temporary.path() / "displaced.bin";
    constexpr std::string_view victim_contents = "leave this file alone";
    constexpr std::string_view output_contents = "safe staged output";
    {
        std::ofstream output{victim, std::ios::binary};
        output << victim_contents;
    }
    SymlinkSwap swap{victim, displaced, {}};
    const auto *first = reinterpret_cast<const std::byte *>(output_contents.data());
    const std::span<const std::byte> bytes{first, output_contents.size()};

    const auto saved = hw::io::detail::write_bytes_atomically_with_test_hook(
        destination, bytes, bytes.size(), swap_staging_path_for_symlink, &swap);

    if (swap.error) {
        GTEST_SKIP() << "filesystem cannot replace a staging file with a symlink: "
                     << swap.error.message();
    }
    EXPECT_FALSE(saved);
    EXPECT_FALSE(std::filesystem::exists(destination));
    EXPECT_EQ(file_contents(victim), victim_contents);
    EXPECT_EQ(file_contents(displaced), output_contents);
}

TEST(ProjectProfileArchiveTests, ZipWriterDoesNotFollowReplacedStagingSymlink) {
    TemporaryDirectory temporary;
    const auto destination = temporary.path() / "output.hwprofile";
    const auto victim = temporary.path() / "victim.bin";
    const auto displaced = temporary.path() / "displaced.hwprofile";
    constexpr std::string_view victim_contents = "leave this file alone";
    {
        std::ofstream output{victim, std::ios::binary};
        output << victim_contents;
    }
    SymlinkSwap swap{victim, displaced, {}};
    const std::vector<ArchiveEntry> entries{{"manifest.json", {std::byte{'{'}, std::byte{'}'}}}};

    const auto saved = hw::io::detail::write_zip_archive_atomically_with_test_hook(
        destination, entries, {}, swap_staging_path_for_symlink, &swap);

    if (swap.error) {
        GTEST_SKIP() << "filesystem cannot replace a staging file with a symlink: "
                     << swap.error.message();
    }
    EXPECT_FALSE(saved);
    EXPECT_FALSE(std::filesystem::exists(destination));
    EXPECT_EQ(file_contents(victim), victim_contents);
    const auto written_archive = hw::io::read_zip_archive(displaced);
    ASSERT_TRUE(written_archive) << written_archive.error().message;
    ASSERT_EQ(written_archive->size(), 1U);
    EXPECT_EQ((*written_archive)[0].name, "manifest.json");
}

} // namespace
