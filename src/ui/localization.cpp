#include "hw/ui/localization.hpp"

#include <QCoreApplication>
#include <QLocale>
#include <QSettings>

namespace hw::ui {

UiLanguage current_ui_language()
{
    static const UiLanguage selected = [] {
        QSettings settings;
        const QString stored = settings.value(QStringLiteral("uiLanguage")).toString();
        if (stored == QStringLiteral("ru")) return UiLanguage::russian;
        if (stored == QStringLiteral("en")) return UiLanguage::english;
        return QLocale::system().language() == QLocale::Russian
            ? UiLanguage::russian : UiLanguage::english;
    }();
    return selected;
}

bool save_ui_language_preference(const UiLanguage language)
{
    QString code;
    switch (language) {
    case UiLanguage::english: code = QStringLiteral("en"); break;
    case UiLanguage::russian: code = QStringLiteral("ru"); break;
    default: return false;
    }
    QSettings settings;
    settings.setValue(QStringLiteral("uiLanguage"), code);
    settings.sync();
    return settings.status() == QSettings::NoError;
}

QString ui_language_code(const UiLanguage language)
{
    switch (language) {
    case UiLanguage::english: return QStringLiteral("en");
    case UiLanguage::russian: return QStringLiteral("ru");
    }
    return {};
}

QString localize_ui_text_for_language(const UiLanguage language, const QObject& context,
                                      const char* english, const char* russian)
{
    if (language == UiLanguage::russian) return QString::fromUtf8(russian);
    return QCoreApplication::translate(context.metaObject()->className(), english);
}

QString localize_ui_text(const QObject& context, const char* english, const char* russian)
{
    return localize_ui_text_for_language(current_ui_language(), context, english, russian);
}

} // namespace hw::ui
