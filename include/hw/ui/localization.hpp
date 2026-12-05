#pragma once

#include <QString>

class QObject;

namespace hw::ui {

enum class UiLanguage {
    english,
    russian,
};

[[nodiscard]] UiLanguage current_ui_language();
[[nodiscard]] bool save_ui_language_preference(UiLanguage language);
[[nodiscard]] QString ui_language_code(UiLanguage language);
[[nodiscard]] QString localize_ui_text_for_language(
    UiLanguage language, const QObject& context, const char* english, const char* russian);
[[nodiscard]] QString localize_ui_text(
    const QObject& context, const char* english, const char* russian);

} // namespace hw::ui
