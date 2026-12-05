#pragma once

#include <gtest/gtest.h>

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QStandardPaths>
#include <QUuid>

#include <utility>

namespace hw::test {

inline void enable_isolated_qt_test_paths()
{
    QStandardPaths::setTestModeEnabled(true);
}

inline void isolate_qt_test_application()
{
    QCoreApplication::setOrganizationName(QStringLiteral("HandwritingStudioTests"));
    QCoreApplication::setApplicationName(
        QStringLiteral("HandwritingStudioTests-%1")
            .arg(QUuid::createUuid().toString(QUuid::WithoutBraces)));
}

class RecoveryFileCleanup final : public ::testing::EmptyTestEventListener {
public:
    void OnTestStart(const ::testing::TestInfo&) override
    {
        const auto app_data = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
        QFile::remove(QDir{app_data}.filePath(QStringLiteral("recovery/last-session.hwproject")));
    }
};

class AppDataDirectoryCleanup final {
public:
    void set_directory(QString path) { path_ = std::move(path); }

    ~AppDataDirectoryCleanup()
    {
        if (!path_.isEmpty()) QDir{path_}.removeRecursively();
    }

private:
    QString path_;
};

} // namespace hw::test
