#include "hw/io/profile_loader.hpp"
#include "hw/ui/bundled_profile_directory.hpp"
#include "hw/ui/main_window.hpp"

#include <QApplication>
#include <QMessageBox>

#include <filesystem>
#include <memory>
#include <vector>

int main(int argc, char** argv)
{
    QApplication application{argc, argv};
    QCoreApplication::setApplicationName(QStringLiteral("Handwriting Studio"));
    QCoreApplication::setApplicationVersion(QStringLiteral("0.1.0"));

    std::vector<hw::ui::ProfileChoice> profiles;
    const std::filesystem::path app_directory{
        QCoreApplication::applicationDirPath().toStdString()};
    const auto sample_profile_paths = hw::ui::bundled_sample_profile_paths(app_directory);
    for (const auto& [name, profile_path] : std::vector<std::pair<QString, std::filesystem::path>>{
             {QStringLiteral("Alphabet and punctuation sample"),
              sample_profile_paths.alphabet_and_punctuation},
             {QStringLiteral("Basic profile sample"), sample_profile_paths.basic}}) {
        const auto loaded = hw::io::load_profile(profile_path);
        if (loaded) {
            profiles.push_back(hw::ui::ProfileChoice{name, *loaded,
                                                       profile_path, true});
        }
    }
    if (profiles.empty()) {
        QMessageBox::critical(nullptr, QObject::tr("Handwriting Studio"),
                              QObject::tr("No valid sample profile could be loaded."));
        return 1;
    }

    hw::ui::MainWindow window{std::move(profiles)};
    window.show();
    return application.exec();
}
