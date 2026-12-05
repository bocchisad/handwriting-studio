#include "hw/io/profile_loader.hpp"

#include <gtest/gtest.h>
#include <zip.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <limits>
#include <map>
#include <memory>
#include <fstream>
#include <set>
#include <string>
#include <string_view>
#include <type_traits>
#include <vector>

namespace {

using hw::domain::ErrorCode;
using hw::io::LoadLimits;
using hw::io::load_profile;

class TemporaryDirectory {
public:
    TemporaryDirectory()
    {
        static std::atomic<unsigned long long> serial{};
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        path_ = std::filesystem::temp_directory_path() /
                ("hw-profile-loader-" + std::to_string(stamp) + "-" +
                 std::to_string(serial.fetch_add(1)));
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

[[nodiscard]] std::string read_text(const std::filesystem::path& path)
{
    std::ifstream stream(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>()};
}

void write_text(const std::filesystem::path& path, const std::string_view contents)
{
    std::filesystem::create_directories(path.parent_path());
    std::ofstream stream(path, std::ios::binary | std::ios::trunc);
    stream.write(contents.data(), static_cast<std::streamsize>(contents.size()));
}

[[nodiscard]] std::filesystem::path sample_directory()
{
    return std::filesystem::path{HW_SOURCE_DIR} / "examples/profile";
}

[[nodiscard]] std::string path_utf8(const std::filesystem::path& path)
{
    const auto encoded = path.u8string();
    return {reinterpret_cast<const char*>(encoded.data()), encoded.size()};
}

void copy_sample_to(const std::filesystem::path& destination)
{
    std::filesystem::copy(sample_directory(), destination,
                          std::filesystem::copy_options::recursive);
}

[[nodiscard]] std::string ligature_metadata(const std::string_view id,
                                             const std::string_view sequence_json)
{
    return "{\"id\":\"" + std::string{id} + "\",\"sequence\":" + std::string{sequence_json} +
           ",\"variants\":[{\"id\":\"001\",\"file\":\"001.svg\",\"kind\":\"stroke\","
           "\"advance\":750,\"baseline\":800,\"weight\":1.0,"
           "\"anchors\":{\"entry\":[20,700],\"exit\":[980,700]}}]}";
}

void write_v2_profile(const std::filesystem::path& root)
{
    copy_sample_to(root);
    write_text(root / "manifest.json",
               R"({"format":"hwprofile","format_version":2,"profile_id":"eaa57f06-0580-4b48-953d-fc6d12ba0001"})");
    write_text(root / "profile.json",
               R"({"id":"eaa57f06-0580-4b48-953d-fc6d12ba0001","name":"Synthetic example","revision":1,"languages":["ru"],"metrics":{"units_per_em":1000,"baseline":800,"x_height":500,"ascender":700,"descender":200},"glyph_keys":["а"],"presets":[{"id":"gentle","name":"Gentle","min_scale":0.96,"max_scale":1.04,"min_shear":-0.04,"max_shear":0.04,"min_tracking_em":-0.01,"max_tracking_em":0.02,"max_join_correction_em":0.08}]})");
    write_text(root / "glyphs/U+0430/metadata.json",
               R"({"key":"а","variants":[{"id":"001","file":"001.svg","kind":"stroke","advance":530,"baseline":800,"weight":1.0,"contexts":["isolated","initial","medial","final"],"anchors":{"entry":[40,700],"exit":[700,650]}},{"id":"002","file":"002.svg","kind":"stroke","advance":520,"baseline":800,"weight":1.0,"contexts":["isolated","initial","medial","final"]}]})");
    write_text(root / "ligatures/aa/metadata.json", ligature_metadata("aa", "[\"а\",\"а\"]"));
    write_text(root / "ligatures/aa/001.svg", read_text(root / "glyphs/U+0430/001.svg"));
}

[[nodiscard]] std::map<std::string, std::string> read_entries(const std::filesystem::path& root)
{
    std::map<std::string, std::string> entries;
    for (const auto& item : std::filesystem::recursive_directory_iterator(root)) {
        if (!item.is_regular_file()) {
            continue;
        }
        const auto relative = std::filesystem::relative(item.path(), root).generic_string();
        entries.emplace(relative, read_text(item.path()));
    }
    return entries;
}

[[nodiscard]] std::filesystem::path write_archive(
    const std::filesystem::path& path,
    const std::map<std::string, std::string>& entries,
    const std::vector<std::string>& symlinks = {})
{
    int error_code{};
    const std::string encoded_path = path_utf8(path);
    zip_t* archive = zip_open(encoded_path.c_str(), ZIP_CREATE | ZIP_TRUNCATE, &error_code);
    if (archive == nullptr) {
        return {};
    }

    bool ok = true;
    for (const auto& [name, content] : entries) {
        zip_source_t* source = zip_source_buffer(archive, content.data(), content.size(), 0);
        if (source == nullptr) {
            ok = false;
            break;
        }
        const zip_int64_t index = zip_file_add(archive, name.c_str(), source, ZIP_FL_ENC_RAW);
        if (index < 0) {
            zip_source_free(source);
            ok = false;
            break;
        }
    }
    if (ok) {
        for (const auto& name : symlinks) {
            zip_source_t* source = zip_source_buffer(archive, "target", 6, 0);
            if (source == nullptr) {
                ok = false;
                break;
            }
            const zip_int64_t index = zip_file_add(archive, name.c_str(), source, ZIP_FL_ENC_RAW);
            if (index < 0 || zip_file_set_external_attributes(
                                  archive, static_cast<zip_uint64_t>(index), 0,
                                  ZIP_OPSYS_UNIX,
                                  static_cast<zip_uint32_t>((0120000U | 0777U) << 16U)) != 0) {
                if (index < 0) {
                    zip_source_free(source);
                }
                ok = false;
                break;
            }
        }
    }
    if (!ok || zip_close(archive) != 0) {
        if (!ok) {
            zip_discard(archive);
        }
        return {};
    }
    return path;
}

[[nodiscard]] bool corrupt_first_archive_payload(const std::filesystem::path& path)
{
    std::fstream stream(path, std::ios::binary | std::ios::in | std::ios::out);
    if (!stream) {
        return false;
    }
    std::array<unsigned char, 30> header{};
    stream.read(reinterpret_cast<char*>(header.data()), static_cast<std::streamsize>(header.size()));
    if (!stream || header[0] != 0x50U || header[1] != 0x4bU || header[2] != 0x03U || header[3] != 0x04U) {
        return false;
    }
    const auto little_u16 = [&](const std::size_t offset) {
        return static_cast<unsigned int>(header[offset]) |
               (static_cast<unsigned int>(header[offset + 1U]) << 8U);
    };
    const auto compressed_size = static_cast<std::uint64_t>(header[18]) |
                                 (static_cast<std::uint64_t>(header[19]) << 8U) |
                                 (static_cast<std::uint64_t>(header[20]) << 16U) |
                                 (static_cast<std::uint64_t>(header[21]) << 24U);
    if (compressed_size == 0U) {
        return false;
    }
    const std::uint64_t data_offset = 30U + little_u16(26U) + little_u16(28U);
    stream.seekg(static_cast<std::streamoff>(data_offset));
    char value{};
    stream.read(&value, 1);
    if (!stream) {
        return false;
    }
    value = static_cast<char>(static_cast<unsigned char>(value) ^ 0x7fU);
    stream.seekp(static_cast<std::streamoff>(data_offset));
    stream.write(&value, 1);
    return static_cast<bool>(stream);
}

[[nodiscard]] bool increase_first_central_uncompressed_size(const std::filesystem::path& path)
{
    std::ifstream input(path, std::ios::binary);
    std::vector<unsigned char> bytes{std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
    if (input.bad() || bytes.size() < 22U) {
        return false;
    }
    const auto read_u32 = [&](const std::size_t offset) {
        return static_cast<std::uint32_t>(bytes[offset]) |
               (static_cast<std::uint32_t>(bytes[offset + 1U]) << 8U) |
               (static_cast<std::uint32_t>(bytes[offset + 2U]) << 16U) |
               (static_cast<std::uint32_t>(bytes[offset + 3U]) << 24U);
    };
    const std::size_t search_begin = bytes.size() > 65'557U ? bytes.size() - 65'557U : 0U;
    std::size_t eocd = bytes.size() - 22U;
    bool found = false;
    while (eocd >= search_begin) {
        if (read_u32(eocd) == 0x06054b50U) {
            found = true;
            break;
        }
        if (eocd == 0U) {
            break;
        }
        --eocd;
    }
    if (!found) {
        return false;
    }
    const std::size_t central = read_u32(eocd + 16U);
    if (central + 46U > bytes.size() || read_u32(central) != 0x02014b50U) {
        return false;
    }
    const auto value = read_u32(central + 24U);
    if (value == std::numeric_limits<std::uint32_t>::max()) {
        return false;
    }
    const std::uint32_t increased = value + 1U;
    for (std::size_t byte = 0; byte < 4U; ++byte) {
        bytes[central + 24U + byte] = static_cast<unsigned char>((increased >> (byte * 8U)) & 0xffU);
    }
    std::ofstream output(path, std::ios::binary | std::ios::trunc);
    output.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    return static_cast<bool>(output);
}

TEST(ProfileLoaderTests, LoadsDirectoryAndArchiveWithTheSameImmutableSnapshot)
{
    const auto directory = sample_directory();
    const auto archive = std::filesystem::path{HW_SOURCE_DIR} / "examples/synthetic.hwprofile";
    const auto before = read_entries(directory);
    const auto archive_before = read_text(archive);

    const auto from_directory = load_profile(directory);
    const auto from_archive = load_profile(archive);

    ASSERT_TRUE(from_directory) << (from_directory ? "" : from_directory.error().message);
    ASSERT_TRUE(from_archive) << (from_archive ? "" : from_archive.error().message);
    EXPECT_EQ((*from_directory)->content_hash, (*from_archive)->content_hash);
    EXPECT_EQ((*from_directory)->id, "eaa57f06-0580-4b48-953d-fc6d12ba0001");
    EXPECT_EQ((*from_directory)->glyphs.size(), 1U);
    EXPECT_EQ((*from_directory)->glyphs.front().variants.size(), 2U);
    EXPECT_EQ(read_entries(directory), before);
    EXPECT_EQ(read_text(archive), archive_before);
    static_assert(std::is_const_v<std::remove_reference_t<decltype(**from_directory)>>);
}

TEST(ProfileLoaderTests, NormalizesDecomposedGlyphKeyWithoutChangingSource)
{
    TemporaryDirectory temporary;
    copy_sample_to(temporary.path() / "profile");
    const auto root = temporary.path() / "profile";
    auto profile_json = read_text(root / "profile.json");
    const auto key = profile_json.find("а");
    ASSERT_NE(key, std::string::npos);
    profile_json.replace(key, std::string{"а"}.size(), "е\u0308");
    write_text(root / "profile.json", profile_json);

    const auto old_glyph = root / "glyphs/U+0430";
    const auto new_glyph = root / "glyphs/U+0451";
    std::filesystem::rename(old_glyph, new_glyph);
    auto metadata = read_text(new_glyph / "metadata.json");
    const auto metadata_key = metadata.find("а");
    ASSERT_NE(metadata_key, std::string::npos);
    metadata.replace(metadata_key, std::string{"а"}.size(), "ё");
    write_text(new_glyph / "metadata.json", metadata);

    const auto loaded = load_profile(root);
    ASSERT_TRUE(loaded) << (loaded ? "" : loaded.error().message);
    ASSERT_EQ((*loaded)->glyphs.size(), 1U);
    EXPECT_EQ((*loaded)->glyphs.front().key, "ё");
    EXPECT_EQ(read_text(root / "profile.json"), profile_json);
}

TEST(ProfileLoaderTests, RejectsGlyphKeysThatCollideAfterNfc)
{
    TemporaryDirectory temporary;
    copy_sample_to(temporary.path() / "profile");
    const auto profile_path = temporary.path() / "profile/profile.json";
    auto profile_json = read_text(profile_path);
    const auto key = profile_json.find("а");
    ASSERT_NE(key, std::string::npos);
    profile_json.replace(key, std::string{"а"}.size(), "е\u0308");
    const auto list_end = profile_json.find("]", profile_json.find("\"glyph_keys\""));
    ASSERT_NE(list_end, std::string::npos);
    profile_json.insert(list_end, ",\"ё\"");
    write_text(profile_path, profile_json);

    const auto loaded = load_profile(temporary.path() / "profile");
    ASSERT_FALSE(loaded);
    EXPECT_EQ(loaded.error().code, ErrorCode::duplicate_id);
}

TEST(ProfileLoaderTests, RejectsMalformedDeepAndDuplicateKeyJson)
{
    TemporaryDirectory temporary;
    copy_sample_to(temporary.path() / "profile");
    const auto root = temporary.path() / "profile";
    write_text(root / "profile.json", "{");
    auto loaded = load_profile(root);
    ASSERT_FALSE(loaded);
    EXPECT_EQ(loaded.error().code, ErrorCode::parse_error);

    write_text(root / "profile.json",
               R"({"id":"eaa57f06-0580-4b48-953d-fc6d12ba0001","id":"eaa57f06-0580-4b48-953d-fc6d12ba0001","name":"Synthetic","revision":1,"languages":["ru"],"metrics":{"units_per_em":1000,"baseline":800,"x_height":500,"ascender":700,"descender":200},"glyph_keys":[]})");
    loaded = load_profile(root);
    ASSERT_FALSE(loaded);
    EXPECT_EQ(loaded.error().code, ErrorCode::parse_error);

    std::string nested = "{\"format\":\"hwprofile\",\"format_version\":1,\"profile_id\":\"eaa57f06-0580-4b48-953d-fc6d12ba0001\",\"extra\":";
    for (int level = 0; level < 70; ++level) {
        nested += "[";
    }
    nested += "0";
    for (int level = 0; level < 70; ++level) {
        nested += "]";
    }
    nested += "}";
    write_text(root / "profile.json",
               R"({"id":"eaa57f06-0580-4b48-953d-fc6d12ba0001","name":"Synthetic","revision":1,"languages":["ru"],"metrics":{"units_per_em":1000,"baseline":800,"x_height":500,"ascender":700,"descender":200},"glyph_keys":[]})");
    write_text(root / "manifest.json", nested);
    loaded = load_profile(root);
    ASSERT_FALSE(loaded);
    EXPECT_EQ(loaded.error().code, ErrorCode::resource_limit);
}

TEST(ProfileLoaderTests, RejectsManifestMismatchAndDuplicateVariantIds)
{
    TemporaryDirectory temporary;
    copy_sample_to(temporary.path() / "profile");
    const auto root = temporary.path() / "profile";
    std::filesystem::remove(root / "profile.json");
    auto loaded = load_profile(root);
    ASSERT_FALSE(loaded);
    EXPECT_EQ(loaded.error().code, ErrorCode::invalid_profile);
    write_text(root / "profile.json", read_text(sample_directory() / "profile.json"));
    write_text(root / "manifest.json",
               R"({"format":"hwprofile","format_version":1,"profile_id":"00000000-0000-4000-8000-000000000000"})");
    loaded = load_profile(root);
    ASSERT_FALSE(loaded);
    EXPECT_EQ(loaded.error().code, ErrorCode::invalid_profile);

    write_text(root / "manifest.json",
               R"({"format":"hwprofile","format_version":1,"profile_id":"eaa57f06-0580-4b48-953d-fc6d12ba0001"})");
    auto metadata = read_text(root / "glyphs/U+0430/metadata.json");
    const auto second_id = metadata.find("002");
    ASSERT_NE(second_id, std::string::npos);
    metadata.replace(second_id, 3, "001");
    write_text(root / "glyphs/U+0430/metadata.json", metadata);
    loaded = load_profile(root);
    ASSERT_FALSE(loaded);
    EXPECT_EQ(loaded.error().code, ErrorCode::duplicate_id);

    metadata = read_text(sample_directory() / "glyphs/U+0430/metadata.json");
    const auto first_id = metadata.find("001");
    ASSERT_NE(first_id, std::string::npos);
    metadata.replace(first_id, 3, "003");
    write_text(root / "glyphs/U+0430/metadata.json", metadata);
    loaded = load_profile(root);
    ASSERT_TRUE(loaded) << (loaded ? "" : loaded.error().message);
    ASSERT_EQ((*loaded)->glyphs.front().variants.size(), 2U);
    EXPECT_EQ((*loaded)->glyphs.front().variants[0].id, "002");
    EXPECT_EQ((*loaded)->glyphs.front().variants[1].id, "003");
}

TEST(ProfileLoaderTests, RejectsBadHashesAndUnsupportedOrInvalidSvg)
{
    TemporaryDirectory temporary;
    copy_sample_to(temporary.path() / "profile");
    const auto root = temporary.path() / "profile";
    write_text(root / "manifest.json",
               R"({"format":"hwprofile","format_version":1,"profile_id":"eaa57f06-0580-4b48-953d-fc6d12ba0001","entry_hashes":{"profile.json":"0000000000000000000000000000000000000000000000000000000000000000"}})");
    auto loaded = load_profile(root);
    ASSERT_FALSE(loaded);
    EXPECT_EQ(loaded.error().code, ErrorCode::hash_mismatch);

    write_text(root / "manifest.json",
               R"({"format":"hwprofile","format_version":1,"profile_id":"eaa57f06-0580-4b48-953d-fc6d12ba0001"})");
    write_text(root / "glyphs/U+0430/001.svg",
               R"(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 600 1000"><path d="M 1 1"/></svg>)");
    loaded = load_profile(root);
    ASSERT_FALSE(loaded);
    EXPECT_EQ(loaded.error().code, ErrorCode::invalid_geometry);

    write_text(root / "glyphs/U+0430/001.svg",
               R"(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 600 1000"><path d="M 0 0 A 2 2 0 0 1 3 3"/></svg>)");
    loaded = load_profile(root);
    ASSERT_FALSE(loaded);
    EXPECT_EQ(loaded.error().code, ErrorCode::unsupported_svg);

    write_text(root / "glyphs/U+0430/001.svg", "<svg");
    loaded = load_profile(root);
    ASSERT_FALSE(loaded);
    EXPECT_EQ(loaded.error().code, ErrorCode::parse_error);
}

TEST(ProfileLoaderTests, EnforcesZeroAdvanceOnlyForCombiningMarks)
{
    TemporaryDirectory temporary;
    copy_sample_to(temporary.path() / "profile");
    const auto root = temporary.path() / "profile";
    auto metadata = read_text(root / "glyphs/U+0430/metadata.json");
    auto advance = metadata.find("\"advance\":530");
    ASSERT_NE(advance, std::string::npos);
    metadata.replace(advance, std::string{"\"advance\":530"}.size(), "\"advance\":0");
    write_text(root / "glyphs/U+0430/metadata.json", metadata);
    auto loaded = load_profile(root);
    ASSERT_FALSE(loaded);
    EXPECT_EQ(loaded.error().code, ErrorCode::invalid_profile);

    const auto profile_path = root / "profile.json";
    auto profile_json = read_text(profile_path);
    const auto key = profile_json.find("а");
    ASSERT_NE(key, std::string::npos);
    profile_json.replace(key, std::string{"а"}.size(), "́");
    write_text(profile_path, profile_json);
    const auto old_glyph = root / "glyphs/U+0430";
    const auto new_glyph = root / "glyphs/U+0301";
    std::filesystem::rename(old_glyph, new_glyph);
    metadata = read_text(new_glyph / "metadata.json");
    const auto metadata_key = metadata.find("а");
    ASSERT_NE(metadata_key, std::string::npos);
    metadata.replace(metadata_key, std::string{"а"}.size(), "́");
    write_text(new_glyph / "metadata.json", metadata);
    loaded = load_profile(root);
    ASSERT_TRUE(loaded) << (loaded ? "" : loaded.error().message);
    EXPECT_EQ((*loaded)->glyphs.front().variants.front().advance, 0.0);
}

TEST(ProfileLoaderTests, RejectsDirectoryTraversalSymlinksAndCaseFoldCollisions)
{
    TemporaryDirectory temporary;
    auto entries = read_entries(sample_directory());
    entries.emplace("../outside.txt", "outside");
    auto archive = write_archive(temporary.path() / "traversal.hwprofile", entries);
    ASSERT_FALSE(archive.empty());
    auto loaded = load_profile(archive);
    ASSERT_FALSE(loaded);
    EXPECT_EQ(loaded.error().code, ErrorCode::invalid_archive);

    entries = read_entries(sample_directory());
    entries.emplace("extra/Readme", "one");
    entries.emplace("extra/readme", "two");
    archive = write_archive(temporary.path() / "case.hwprofile", entries);
    ASSERT_FALSE(archive.empty());
    loaded = load_profile(archive);
    ASSERT_FALSE(loaded);
    EXPECT_EQ(loaded.error().code, ErrorCode::invalid_archive);

    for (const std::string unsafe_name : {"/absolute", "C:/drive", "//server/share", "a/../../outside"}) {
        entries = read_entries(sample_directory());
        entries.emplace(unsafe_name, "outside");
        archive = write_archive(temporary.path() / "unsafe.hwprofile", entries);
        ASSERT_FALSE(archive.empty());
        loaded = load_profile(archive);
        ASSERT_FALSE(loaded);
        EXPECT_EQ(loaded.error().code, ErrorCode::invalid_archive) << unsafe_name;
    }

    const auto directory = temporary.path() / "symlink-profile";
    copy_sample_to(directory);
    std::filesystem::create_symlink(directory / "profile.json", directory / "glyphs/link.json");
    loaded = load_profile(directory);
    ASSERT_FALSE(loaded);
    EXPECT_EQ(loaded.error().code, ErrorCode::invalid_archive);
}

TEST(ProfileLoaderTests, RejectsArchiveSymlinksInvalidUtf8AndTruncatedArchives)
{
    TemporaryDirectory temporary;
    const auto entries = read_entries(sample_directory());
    auto archive = write_archive(temporary.path() / "symlink.hwprofile", entries,
                                 {"glyphs/U+0430/link"});
    ASSERT_FALSE(archive.empty());
    auto loaded = load_profile(archive);
    ASSERT_FALSE(loaded);
    EXPECT_EQ(loaded.error().code, ErrorCode::invalid_archive);

    auto invalid_name_entries = entries;
    invalid_name_entries.emplace(std::string("invalid-\xFF.txt", 13), "bad-name");
    archive = write_archive(temporary.path() / "utf8.hwprofile", invalid_name_entries);
    ASSERT_FALSE(archive.empty());
    loaded = load_profile(archive);
    ASSERT_FALSE(loaded);
    EXPECT_EQ(loaded.error().code, ErrorCode::invalid_utf8);

    archive = write_archive(temporary.path() / "truncated.hwprofile", entries);
    ASSERT_FALSE(archive.empty());
    std::filesystem::resize_file(archive, std::filesystem::file_size(archive) - 12U);
    loaded = load_profile(archive);
    ASSERT_FALSE(loaded);
    EXPECT_EQ(loaded.error().code, ErrorCode::invalid_archive);

    archive = write_archive(temporary.path() / "declared-size.hwprofile", entries);
    ASSERT_FALSE(archive.empty());
    ASSERT_TRUE(increase_first_central_uncompressed_size(archive));
    loaded = load_profile(archive);
    ASSERT_FALSE(loaded);
    EXPECT_EQ(loaded.error().code, ErrorCode::invalid_archive);

    archive = write_archive(temporary.path() / "crc.hwprofile", entries);
    ASSERT_FALSE(archive.empty());
    ASSERT_TRUE(corrupt_first_archive_payload(archive));
    loaded = load_profile(archive);
    ASSERT_FALSE(loaded);
    EXPECT_EQ(loaded.error().code, ErrorCode::invalid_archive);
}

TEST(ProfileLoaderTests, EnforcesCompressedExpandedEntryCountAndSvgLimits)
{
    TemporaryDirectory temporary;
    const auto archive = write_archive(temporary.path() / "limits.hwprofile",
                                       read_entries(sample_directory()));
    ASSERT_FALSE(archive.empty());

    LoadLimits limits;
    limits.max_compressed_archive_bytes = 1;
    auto loaded = load_profile(archive, limits);
    ASSERT_FALSE(loaded);
    EXPECT_EQ(loaded.error().code, ErrorCode::resource_limit);

    limits = {};
    limits.max_expanded_bytes = 16;
    loaded = load_profile(archive, limits);
    ASSERT_FALSE(loaded);
    EXPECT_EQ(loaded.error().code, ErrorCode::resource_limit);

    limits = {};
    limits.max_entries = 1;
    loaded = load_profile(archive, limits);
    ASSERT_FALSE(loaded);
    EXPECT_EQ(loaded.error().code, ErrorCode::resource_limit);

    limits = {};
    limits.max_entry_bytes = 4;
    loaded = load_profile(archive, limits);
    ASSERT_FALSE(loaded);
    EXPECT_EQ(loaded.error().code, ErrorCode::resource_limit);

    limits = {};
    limits.svg.max_bytes = 8;
    loaded = load_profile(archive, limits);
    ASSERT_FALSE(loaded);
    EXPECT_EQ(loaded.error().code, ErrorCode::resource_limit);

    limits = {};
    limits.svg.geometry.max_commands = 5;
    loaded = load_profile(archive, limits);
    ASSERT_FALSE(loaded);
    EXPECT_EQ(loaded.error().code, ErrorCode::resource_limit);
}

TEST(ProfileLoaderTests, LoadsV2ContextAnchorsLigaturesAndPresets)
{
    TemporaryDirectory temporary;
    const auto root = temporary.path() / "v2-profile";
    write_v2_profile(root);

    const auto loaded = load_profile(root);

    ASSERT_TRUE(loaded) << (loaded ? "" : loaded.error().message);
    ASSERT_EQ((*loaded)->presets.size(), 1U);
    EXPECT_EQ((*loaded)->presets.front().id, "gentle");
    ASSERT_EQ((*loaded)->glyphs.front().variants.size(), 2U);
    ASSERT_TRUE((*loaded)->glyphs.front().variants.front().anchors.has_value());
    ASSERT_TRUE((*loaded)->glyphs.front().variants.front().anchors->entry.has_value());
    EXPECT_EQ((*loaded)->glyphs.front().variants.front().anchors->entry->x, 40.0);
    ASSERT_EQ((*loaded)->ligatures.size(), 1U);
    EXPECT_EQ((*loaded)->ligatures.front().id, "aa");
    EXPECT_EQ((*loaded)->ligatures.front().sequence, (std::vector<std::string>{"а", "а"}));
    ASSERT_EQ((*loaded)->ligatures.front().variants.size(), 1U);
    ASSERT_EQ((*loaded)->ligatures.front().variants.front().paths.size(), 1U);
    EXPECT_TRUE((*loaded)->ligatures.front().variants.front().anchors.has_value());
}

TEST(ProfileLoaderTests, LoadsSyntheticM6CursiveFixtureThroughRealProfileLoader)
{
    const auto path = std::filesystem::path{HW_SOURCE_DIR} / "examples/m6-cursive-profile";
    const auto loaded = load_profile(path);

    ASSERT_TRUE(loaded) << (loaded ? "" : loaded.error().message);
    ASSERT_EQ((*loaded)->presets.size(), 2U);
    ASSERT_EQ((*loaded)->ligatures.size(), 1U);
    EXPECT_EQ((*loaded)->ligatures.front().sequence, (std::vector<std::string>{"a", "b"}));
    const auto glyph_a = std::ranges::find((*loaded)->glyphs, std::string{"a"},
                                          &hw::profile::Glyph::key);
    ASSERT_NE(glyph_a, (*loaded)->glyphs.end());
    ASSERT_EQ(glyph_a->variants.size(), 4U);
    std::set<hw::profile::GlyphContext> contexts;
    for (const auto& variant : glyph_a->variants) {
        ASSERT_EQ(variant.contexts.size(), 1U);
        contexts.insert(variant.contexts.front());
    }
    EXPECT_EQ(contexts.size(), 4U);
    EXPECT_TRUE(glyph_a->variants.front().anchors.has_value());
}

TEST(ProfileLoaderTests, V1ProfileKeepsLegacyNoAnchorAndNoLigatureSemantics)
{
    const auto v1_profile = std::filesystem::path{HW_SOURCE_DIR} / "examples/synthetic-generation-profile";
    const auto loaded = load_profile(v1_profile);

    ASSERT_TRUE(loaded) << (loaded ? "" : loaded.error().message);
    EXPECT_TRUE((*loaded)->presets.empty());
    EXPECT_TRUE((*loaded)->ligatures.empty());
    EXPECT_FALSE((*loaded)->glyphs.front().variants.front().anchors.has_value());
    for (const auto& glyph : (*loaded)->glyphs) {
        for (const auto& variant : glyph.variants) {
            EXPECT_TRUE(variant.contexts.empty());
        }
    }
}

TEST(ProfileLoaderTests, RejectsV2ContextMetadataInV1Profile)
{
    TemporaryDirectory temporary;
    const auto root = temporary.path() / "v1-contexts";
    copy_sample_to(root);
    write_text(root / "manifest.json",
               R"({"format":"hwprofile","format_version":1,"profile_id":"eaa57f06-0580-4b48-953d-fc6d12ba0001"})");
    const auto metadata_path = root / "glyphs/U+0430/metadata.json";
    std::string metadata = read_text(metadata_path);
    const std::string existing_contexts = R"(,"contexts":["isolated","initial","medial","final"])";
    for (std::size_t position = metadata.find(existing_contexts);
         position != std::string::npos; position = metadata.find(existing_contexts, position)) {
        metadata.erase(position, existing_contexts.size());
    }
    const std::string legacy_field = R"("weight":1.0)";
    const auto position = metadata.find(legacy_field);
    ASSERT_NE(position, std::string::npos);
    metadata.replace(position, legacy_field.size(), R"("weight":1.0,"contexts":["initial"])" );
    write_text(metadata_path, metadata);

    const auto loaded = load_profile(root);

    ASSERT_FALSE(loaded);
    EXPECT_EQ(loaded.error().code, ErrorCode::unsupported_feature);
}

TEST(ProfileLoaderTests, RejectsDuplicateLigatureSequences)
{
    TemporaryDirectory temporary;
    const auto root = temporary.path() / "duplicate-sequence";
    write_v2_profile(root);
    write_text(root / "ligatures/aa2/metadata.json", ligature_metadata("aa2", "[\"а\",\"а\"]"));
    write_text(root / "ligatures/aa2/001.svg", read_text(root / "glyphs/U+0430/001.svg"));

    const auto loaded = load_profile(root);

    ASSERT_FALSE(loaded);
    EXPECT_EQ(loaded.error().code, ErrorCode::duplicate_id);
}

TEST(ProfileLoaderTests, RejectsLigatureSequencesThatCollideAfterNfc)
{
    TemporaryDirectory temporary;
    const auto root = temporary.path() / "nfc-sequence-collision";
    write_v2_profile(root);
    std::string profile_json = read_text(root / "profile.json");
    const std::string old_keys = "\"glyph_keys\":[\"а\"]";
    const auto position = profile_json.find(old_keys);
    ASSERT_NE(position, std::string::npos);
    profile_json.replace(position, old_keys.size(), "\"glyph_keys\":[\"а\",\"é\"]");
    write_text(root / "profile.json", profile_json);
    write_text(root / "glyphs/U+00E9/metadata.json",
               R"({"key":"é","variants":[{"id":"001","file":"001.svg","kind":"stroke","advance":530,"baseline":800,"weight":1.0,"contexts":["isolated","initial","medial","final"]}]})");
    write_text(root / "glyphs/U+00E9/001.svg", read_text(root / "glyphs/U+0430/001.svg"));
    const std::string decomposed{"e\xcc\x81"};
    write_text(root / "ligatures/accent-decomposed/metadata.json",
               ligature_metadata("accent-decomposed", "[\"а\",\"" + decomposed + "\"]"));
    write_text(root / "ligatures/accent-decomposed/001.svg", read_text(root / "glyphs/U+0430/001.svg"));
    write_text(root / "ligatures/accent-composed/metadata.json",
               ligature_metadata("accent-composed", "[\"а\",\"é\"]"));
    write_text(root / "ligatures/accent-composed/001.svg", read_text(root / "glyphs/U+0430/001.svg"));

    const auto loaded = load_profile(root);

    ASSERT_FALSE(loaded);
    EXPECT_EQ(loaded.error().code, ErrorCode::duplicate_id);
}

TEST(ProfileLoaderTests, RejectsUnknownLigatureMetadataAndMissingSvg)
{
    TemporaryDirectory temporary;
    const auto root = temporary.path() / "bad-ligature-metadata";
    write_v2_profile(root);
    std::string metadata = read_text(root / "ligatures/aa/metadata.json");
    ASSERT_FALSE(metadata.empty());
    metadata.pop_back();
    metadata += ",\"unexpected\":true}";
    write_text(root / "ligatures/aa/metadata.json", metadata);
    auto loaded = load_profile(root);
    ASSERT_FALSE(loaded);
    EXPECT_EQ(loaded.error().code, ErrorCode::unsupported_feature);

    const auto missing_svg_root = temporary.path() / "missing-ligature-svg";
    write_v2_profile(missing_svg_root);
    ASSERT_TRUE(std::filesystem::remove(missing_svg_root / "ligatures/aa/001.svg"));
    loaded = load_profile(missing_svg_root);
    ASSERT_FALSE(loaded);
    EXPECT_EQ(loaded.error().code, ErrorCode::invalid_profile);
}

TEST(ProfileLoaderTests, RejectsLigatureArchiveTraversal)
{
    TemporaryDirectory temporary;
    const auto root = temporary.path() / "traversal-profile";
    write_v2_profile(root);
    auto entries = read_entries(root);
    entries.emplace("ligatures/../escape.svg", read_text(root / "glyphs/U+0430/001.svg"));
    const auto archive = write_archive(temporary.path() / "traversal.hwprofile", entries);
    ASSERT_FALSE(archive.empty());

    const auto loaded = load_profile(archive);

    ASSERT_FALSE(loaded);
    EXPECT_EQ(loaded.error().code, ErrorCode::invalid_archive);
}

TEST(ProfileLoaderTests, RejectsV1AnchorsInvalidLigatureSvgAndAggregateLigatureOverflow)
{
    TemporaryDirectory temporary;
    const auto v1_root = temporary.path() / "v1-anchor";
    copy_sample_to(v1_root);
    std::string glyph_metadata = read_text(v1_root / "glyphs/U+0430/metadata.json");
    const auto variant_close = glyph_metadata.find("\"weight\":1.0");
    ASSERT_NE(variant_close, std::string::npos);
    glyph_metadata.insert(variant_close + std::string{"\"weight\":1.0"}.size(),
                          ",\"anchors\":{\"exit\":[400,700]}");
    write_text(v1_root / "glyphs/U+0430/metadata.json", glyph_metadata);
    auto loaded = load_profile(v1_root);
    ASSERT_FALSE(loaded);
    EXPECT_EQ(loaded.error().code, ErrorCode::unsupported_feature);

    const auto invalid_svg_root = temporary.path() / "invalid-ligature-svg";
    write_v2_profile(invalid_svg_root);
    write_text(invalid_svg_root / "ligatures/aa/001.svg",
               R"(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 600 1000"><path d="M 1 1"/></svg>)");
    loaded = load_profile(invalid_svg_root);
    ASSERT_FALSE(loaded);
    EXPECT_EQ(loaded.error().code, ErrorCode::invalid_geometry);

    const auto aggregate_root = temporary.path() / "aggregate-ligature-paths";
    write_v2_profile(aggregate_root);
    write_text(aggregate_root / "ligatures/aa/metadata.json",
               R"({"id":"aa","sequence":["а","а"],"variants":[{"id":"001","file":"001.svg","kind":"stroke","advance":750,"baseline":800,"weight":1.0},{"id":"002","file":"001.svg","kind":"stroke","advance":750,"baseline":800,"weight":1.0},{"id":"003","file":"001.svg","kind":"stroke","advance":750,"baseline":800,"weight":1.0}]})");
    LoadLimits limits;
    limits.svg.geometry.max_commands = 12U;
    loaded = load_profile(aggregate_root, limits);
    ASSERT_FALSE(loaded);
    EXPECT_EQ(loaded.error().code, ErrorCode::resource_limit);
}

} // namespace
