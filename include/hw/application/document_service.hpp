#pragma once

#include "hw/domain/result.hpp"
#include "hw/engine/generator.hpp"
#include "hw/profile/profile.hpp"

#include <cstdint>
#include <memory>
#include <stop_token>
#include <string>

namespace hw::application {

struct GenerateDocumentRequest {
    std::uint64_t revision{};
    std::shared_ptr<const profile::ProfileSnapshot> profile;
    std::string source_text;
    engine::GenerationSettings settings;
};

struct GenerateDocumentResponse {
    std::uint64_t revision{};
    engine::GenerationResult generated;
};

// This use case has no Qt types. The caller owns scheduling and discards a
// response whose revision is no longer current.
[[nodiscard]] domain::Result<GenerateDocumentResponse> generate_document(
    GenerateDocumentRequest request,
    std::stop_token stop_token = {});

} // namespace hw::application
