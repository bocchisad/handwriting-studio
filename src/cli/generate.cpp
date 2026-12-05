#include "hw/cli/generate.hpp"

#include "hw/application/scene_codec.hpp"
#include "hw/domain/result.hpp"
#include "hw/engine/generator.hpp"
#include "hw/io/profile_loader.hpp"

#include <charconv>
#include <cstdint>
#include <filesystem>
#include <ostream>
#include <string>
#include <string_view>

namespace hw::cli {

int run_generate_command(const std::span<const std::string_view> arguments,
                         std::ostream& output,
                         std::ostream& errors)
{
    if (arguments.size() != 6U || arguments[0] != "generate" || arguments[1].empty() ||
        arguments[2] != "--text" || arguments[4] != "--seed") {
        errors << "Usage: hwcli generate <profile> --text <utf8> --seed <uint64>\n";
        return 2;
    }
    if (arguments[5].empty()) {
        errors << "INVALID_ARGUMENT: seed must be an unsigned decimal integer in uint64 range\n";
        return 2;
    }
    std::uint64_t seed{};
    const auto* begin = arguments[5].data();
    const auto* end = begin + arguments[5].size();
    const auto parsed_seed = std::from_chars(begin, end, seed);
    if (parsed_seed.ec != std::errc{} || parsed_seed.ptr != end) {
        errors << "INVALID_ARGUMENT: seed must be an unsigned decimal integer in uint64 range\n";
        return 2;
    }

    const auto loaded = io::load_profile(std::filesystem::path{std::string{arguments[1]}});
    if (!loaded) {
        errors << domain::error_code_name(loaded.error().code) << ": " << loaded.error().message << '\n';
        return 1;
    }
    engine::GenerationSettings settings;
    settings.seed = seed;
    const auto generated = engine::generate(arguments[3], **loaded, settings);
    if (!generated) {
        errors << domain::error_code_name(generated.error().code) << ": " << generated.error().message << '\n';
        return 1;
    }
    const auto scene_json = application::serialize_scene_json(*generated);
    if (!scene_json) {
        errors << domain::error_code_name(scene_json.error().code) << ": " << scene_json.error().message << '\n';
        return 1;
    }
    output << *scene_json << '\n';
    return 0;
}

} // namespace hw::cli
