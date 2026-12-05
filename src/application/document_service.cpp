#include "hw/application/document_service.hpp"

#include <utility>

namespace hw::application {

domain::Result<GenerateDocumentResponse> generate_document(GenerateDocumentRequest request,
                                                            const std::stop_token stop_token)
{
    if (!request.profile) {
        return std::unexpected{domain::Error{domain::ErrorCode::invalid_argument,
                                             "generation request has no profile snapshot"}};
    }
    if (stop_token.stop_requested()) {
        return std::unexpected{domain::Error{domain::ErrorCode::operation_cancelled,
                                             "generation was cancelled"}};
    }
    auto generated = engine::generate(request.source_text, *request.profile,
                                      request.settings, stop_token);
    if (!generated) {
        return std::unexpected{generated.error()};
    }
    return GenerateDocumentResponse{request.revision, std::move(*generated)};
}

} // namespace hw::application
