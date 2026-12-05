# Handwriting Studio — Codex Development Kit

Версия спецификации: 1.0. Назначение: разработка локального редактора художественного рукописного текста на основе собственных образцов. M0–M8 приняты; M9 — укрепление релизной сборки — продолжается. Приложение включает Qt-free ядро C++23, ограниченный SVG-импорт, детерминированную генерацию, редактор символов и документов, автономные проекты, экспорт SVG/PDF/PNG и опциональный импорт сканов. Пользовательские инструкции собраны в [двуязычном руководстве](docs/USER_GUIDE.md); текущее состояние и доказательства сборок находятся в `STATUS.md`.

## Начало работы
1. Клонируйте репозиторий или откройте его существующую рабочую копию; перед изменением проверьте `AGENTS.md` и текущее состояние git.
2. Для сборки ядра используйте шаги из `docs/BUILD.md`. Для окна Qt задайте `HW_QT_ROOT` на установленный официальный Qt SDK и примените пресет `gui-dev`.
3. Выполняйте этапы по порядку из `ROADMAP.md`. Проверяйте результаты и `STATUS.md` перед переходом к следующему этапу.
4. После каждого этапа проверяйте сборку, тесты, демонстрацию и `STATUS.md`. Не смешивайте незавершённые этапы.

Для работы с настольным приложением см. [Руководство пользователя](docs/USER_GUIDE.md) (русский и английский). Локальный macOS-пакет M9 не одобрен для распространения, пока владелец не проверит лицензии приложения и Qt.

## Проверка профиля

Соберите проект по инструкциям в `docs/BUILD.md`, затем выполните `out/build/dev/hwcli validate-profile examples/profile` или укажите архив `.hwprofile`. Команда проверяет входные данные без их изменения и печатает ID, ревизию, число символов/вариантов и SHA-256. Для проверки генератора запустите `out/build/dev/hwcli generate examples/synthetic-generation-profile --text "hello, world!" --seed 42`; CLI выведет версионированную сцену JSON с исходными диапазонами, диагностикой и раскрытием о цифровом происхождении.

## CLI-экспорт (GUI-enabled сборка)

Для PDF всех страниц или SVG выбранной страницы выполните после `gui-dev`:

```sh
out/build/gui-dev/hwcli export examples/synthetic-generation-profile \
  --text "hello, world!" --seed 42 --format pdf --output document.pdf \
  --background ruled --background-color '#fffdf7ff'

out/build/gui-dev/hwcli export examples/synthetic-generation-profile \
  --text "hello, world!" --seed 42 --format svg --page 1 --output page.svg
```

PNG требует `--page` и принимает `--dpi 72..600`. CLI экспорт доступен только в сборке с Qt; core-only CLI остаётся без Qt. Существующий файл не заменяется без `--force`; ход PDF-экспорта выводится в stderr.

## Визуальная проверка M6

Для детерминированного сравнения дискретного fallback, authored ligature и anchor-aligned варианта выполните `cmake --build --preset gui-dev --target hw_m6_visual_qa --parallel 4`, затем `QT_QPA_PLATFORM=offscreen out/build/gui-dev/hw_m6_visual_qa examples/m6-cursive-profile out/qa/m6-cursive-comparison.png`. Сравнение рисуется общим scene renderer; описание результата и принятые различия находятся в `docs/QA.md`.

## Карта документации
| Файл | Назначение |
|---|---|
| AGENTS.md | Постоянные инструкции для Codex |
| SPEC.md | Продуктовые требования, сценарии, границы |
| ARCHITECTURE.md | Слои, CMake targets, модели и интерфейсы |
| ROADMAP.md | M0–M9, зависимости, критерии приёмки |
| PLANS.md | Формат плана сложных изменений |
| STATUS.md | Текущее состояние (обновлять после работы) |
| docs/FORMATS.md | SVG, JSON, контейнеры, миграции |
| docs/ENGINE.md | Геометрия, типографика, компоновка и инварианты |
| docs/UI.md | Рабочие пространства и пользовательские сценарии |
| docs/BUILD.md | Инструменты, зависимости, CI, упаковка |
| docs/USER_GUIDE.md | Пользовательские сценарии на русском и английском |
| docs/QA.md | Тесты, метрики, безопасность, критерии релиза |
| docs/plans/M6-artistic-cursive.md | План и свидетельства приёмки M6 |
| examples/profile/ | Минимальный иллюстративный SVG-профиль |
| prompts/ | Старт, продолжение и независимая проверка |

## Принятые решения и открытые вопросы
Целевой стек C++23, Qt 6 Widgets, CMake, Ninja, vcpkg. Основной формат — SVG + JSON, SQLite только индекс. На M0 агент должен определить реально доступные компиляторы, выбрать конкретную совместимую версию Qt, зафиксировать зависимости, проверить их лицензии и сборку. Целевые метрики являются гипотезами до измерений. Сначала LTR, кириллица, латиница, цифры и знаки; полноценное RTL, сложное Unicode shaping и формулы — вне v1. Стратегия лицензирования проекта остаётся решением владельца. Пример в `examples/` синтетический, не почерк пользователя.

## Справочная документация
- Codex / репозиторные инструкции: https://developers.openai.com/cookbook/examples/codex/iterating-development-workflows-with-codex
- Codex / ExecPlan: https://developers.openai.com/cookbook/articles/codex_exec_plans
- Qt Paint System: https://doc.qt.io/qt-6/paintsystem.html
- Qt SVG: https://doc.qt.io/qt-6/qsvgrenderer.html
- Qt PDF: https://doc.qt.io/qt-6/qpdfwriter.html
- vcpkg manifest: https://learn.microsoft.com/en-us/vcpkg/concepts/manifest-mode
