#include "hw/cli/validate_profile.hpp"

#include "hw/domain/result.hpp"
#include "hw/io/profile_loader.hpp"

#include <filesystem>
#include <ostream>
#include <string>

namespace hw::cli {

int run_validate_profile_command(const std::span<const std::string_view> arguments,
                                 std::ostream& output,
                                 std::ostream& errors)
{
    if (arguments.size() != 2U || arguments[0] != "validate-profile" || arguments[1].empty()) {
        errors << "Usage: hwcli validate-profile <path>\n";
        return 2;
    }

    const std::filesystem::path source{std::string{arguments[1]}};
    const auto loaded = io::load_profile(source);
    if (!loaded) {
        errors << domain::error_code_name(loaded.error().code) << ": " << loaded.error().message << '\n';
        return 1;
    }

    std::size_t variant_count = 0;
    for (const auto& glyph : (*loaded)->glyphs) {
        variant_count += glyph.variants.size();
    }
    output << "Valid profile\n"
           << "ID: " << (*loaded)->id << '\n'
           << "Revision: " << (*loaded)->revision << '\n'
           << "Glyphs: " << (*loaded)->glyphs.size() << '\n'
           << "Variants: " << variant_count << '\n'
           << "SHA-256: " << (*loaded)->content_hash << '\n';
    return 0;
}

} // namespace hw::cli
