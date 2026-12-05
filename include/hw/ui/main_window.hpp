#pragma once

#include "hw/ui/profile_choice.hpp"

#include <QMainWindow>
#include <QString>

#include <filesystem>
#include <memory>
#include <vector>

namespace hw::ui {

struct MainWindowOptions {
    std::filesystem::path app_data_directory;
    int autosave_interval_ms{30'000};
    bool prompt_for_recovery{true};
};

class MainWindow final : public QMainWindow {
public:
    explicit MainWindow(std::vector<ProfileChoice> profiles, QWidget* parent = nullptr,
                        MainWindowOptions options = {});
    ~MainWindow() override;

private:
    class Private;
    std::unique_ptr<Private> private_;
};

} // namespace hw::ui
