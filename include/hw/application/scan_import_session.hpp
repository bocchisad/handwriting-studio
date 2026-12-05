#pragma once

#include "hw/import/scan_import.hpp"

#include <cstddef>
#include <memory>
#include <span>
#include <string>
#include <string_view>

namespace hw::application {

enum class ScanImportAction {
    skip,
    append,
    replace,
};

struct ScanImportDecision {
    std::string template_id;
    std::string cell_id;
    std::string glyph_key;
    ScanImportAction action{ScanImportAction::append};
    std::string existing_variant_id;
    bool replacement_confirmed{};
    import::CellCandidate candidate;
};

class ScanImportSession final {
public:
    static constexpr std::size_t max_batch_path_commands{250'000U};

    [[nodiscard]] static domain::Result<ScanImportSession> begin(
        std::shared_ptr<const profile::ProfileSnapshot> target_profile,
        profile::ProfileMetrics source_metrics);

    // Returns a fully validated draft at the base revision; the normal profile save creates the next revision.
    // The immutable target remains unchanged on every error.
    [[nodiscard]] domain::Result<profile::ProfileSnapshot> apply_batch(
        std::span<const ScanImportDecision> decisions) const;

    [[nodiscard]] const profile::ProfileSnapshot& target() const noexcept;
    [[nodiscard]] const profile::ProfileMetrics& source_metrics() const noexcept;

private:
    ScanImportSession(std::shared_ptr<const profile::ProfileSnapshot> target_profile,
                      profile::ProfileMetrics source_metrics);

    std::shared_ptr<const profile::ProfileSnapshot> target_profile_;
    profile::ProfileMetrics source_metrics_;
};

} // namespace hw::application
