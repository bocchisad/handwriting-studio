#pragma once

#include "hw/profile/profile.hpp"

#include <QMetaType>
#include <QString>

#include <filesystem>
#include <memory>
#include <optional>
#include <utility>

namespace hw::ui {

struct ProfileChoice {
    ProfileChoice(QString display, std::shared_ptr<const profile::ProfileSnapshot> value,
                  std::optional<std::filesystem::path> source = std::nullopt,
                  bool is_read_only = true)
        : display_name{std::move(display)}, snapshot{std::move(value)},
          source_path{std::move(source)}, read_only{is_read_only}
    {
    }

    QString display_name;
    std::shared_ptr<const profile::ProfileSnapshot> snapshot;
    std::optional<std::filesystem::path> source_path;
    bool read_only{true};
};

} // namespace hw::ui

Q_DECLARE_METATYPE(hw::ui::ProfileChoice)
