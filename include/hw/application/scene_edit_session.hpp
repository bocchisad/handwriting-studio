#pragma once

#include "hw/engine/generator.hpp"

#include <cstdint>
#include <memory>

namespace hw::application {

class SceneEditSession {
public:
    [[nodiscard]] static domain::Result<SceneEditSession> begin(
        std::shared_ptr<const engine::Scene> scene);

    [[nodiscard]] const engine::Scene& scene() const noexcept;

    [[nodiscard]] domain::Result<void> translate_item(
        std::uint64_t placement_id, geometry::Point delta_mm);

    [[nodiscard]] domain::Result<void> restore_item(
        std::uint64_t placement_id, const engine::SceneItem& snapshot);

private:
    explicit SceneEditSession(engine::Scene scene);

    engine::Scene draft_;
};

} // namespace hw::application
