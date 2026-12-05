# Руководство пользователя / User Guide

Handwriting Studio creates editable digital artwork from the SVG glyphs in a profile. Generated pages are always identified as digitally generated; the app does not claim that they are a person's physical handwriting. The bundled profiles are synthetic examples.

## Русский

### Выбор профиля и поиск символа

Выберите профиль в поле **Профиль** на панели **Документ**. В комплект входят синтетический профиль латиницы и минимальный пример кириллической буквы. Вкладка **Редактор символов** показывает ключи профиля; используйте поиск по символу или коду Unicode и фильтры покрытия, чтобы найти отсутствующий или незаполненный ключ. Встроенные примеры доступны только для чтения. Используйте только собственные образцы или материалы, на использование которых у вас есть разрешение. Чтобы сохранить собственную редакцию, используйте команду сохранения профиля в редакторе: приложение запишет новую ревизию `.hwprofile`, не меняя пример.

### Создание документа и страницы

Введите или вставьте текст UTF-8 на панели **Документ**. На панели настроек выберите A4, A5, Letter или **Произвольный** размер (ширина и высота задаются в миллиметрах), поля, межстрочный интервал, начальное число и параметры стиля. Фон страницы может быть чистым, линованным или сеткой; цвет задаётся отдельно. Нажмите **Создать предпросмотр**. **Новый вариант** повторяет генерацию с новым вариантом оформления. Для многополосного результата используйте номера страниц и навигацию над холстом. Недостающие символы и ошибки компоновки отображаются в диагностике; экспорт сцены с блокирующими ошибками недоступен.

### Редактирование символов и сцены

В редакторе можно добавлять и менять варианты символа, рисовать и редактировать узлы, менять метрики и стиль, отменять и повторять действия. Сохранение профиля создаёт новую ревизию. Предпросмотр документа остаётся прежним, пока вы явно не запустите генерацию заново. Для точечной правки сгенерированной страницы включите **Править размещение**, выберите символ и перетащите его в пределах страницы; используйте команды отмены/повтора размещения.

### Сохранение, повторное открытие и восстановление

Выберите **Файл → Сохранить проект как…** для первого сохранения `.hwproject`; позднее используйте **Сохранить проект** или **Файл → Открыть проект…**. Проект включает настройки, использованный профиль и зафиксированную сцену, поэтому его можно открыть без исходной папки профиля и без автоматической повторной генерации. Команда **Сохранить проект** после открытия восстановления предложит указать путь.

Приложение периодически сохраняет отдельный файл восстановления в папку данных пользователя. При следующем запуске выберите **Восстановить** или **Удалить**. Восстановление не перезаписывает именованный проект. При явной замене существующего проекта рядом создаётся или обновляется один файл `имя.hwproject.bak` с предыдущими байтами. Первая запись и автосохранение восстановления такой файл не создают.

### Импорт скана шаблона

В сборке с поддержкой сканов откройте **Инструменты → Создать лист шаблона**, чтобы получить PDF и соседний `.hwtemplate`. Распечатайте лист без изменения масштаба, заполните символы и отсканируйте страницы. Затем выберите **Инструменты → Импортировать скан шаблона…**, соответствующий `.hwtemplate` и PNG, JPEG или одностраничные TIFF изображения. Просмотрите сопоставление и рамки ячеек, исправьте ключ/обрезку или явно пропустите пустую ячейку. Добавление варианта является поведением по умолчанию; замена существующего требует отдельного подтверждения. Импорт не выполняет OCR и не распознаёт автора.

### Экспорт

Кнопки экспорта находятся в панели настроек и меню **Файл**. PDF включает все страницы. SVG и PNG сохраняют выбранную страницу; для PNG выберите DPI в диапазоне 72–600. Выберите фон страницы и место сохранения. Существующий файл требует подтверждения замены; отмена экспорта оставляет прежний файл неизменным. Во всех экспортируемых документах сохраняется указание на цифровое происхождение.

### Клавиатура, доступность и ограничения

Главные команды доступны в меню **Файл**, **Правка**, **Профиль**, **Вид** и **Инструменты**; стандартные сочетания открытия, сохранения, отмены и закрытия окна показаны самим Qt для текущей ОС. У элементов есть доступные имена, можно скрывать боковые панели через **Вид**, а длинные панели прокручиваются. Настройка языка **Русский/English** применяется после перезапуска.

Поддерживаются слева направо латиница, кириллица, цифры и знаки в пределах покрытия выбранного профиля. Полноценное RTL и сложная Unicode-типографика не поддерживаются. Не используйте приложение для имитации чужого почерка или подписи; цифровую композицию нельзя выдавать за рукописный оригинал. Пакет M9 проверен только на arm64 macOS; лицензии приложения и Qt ещё требуют решения владельца, поэтому локальный артефакт не разрешён к распространению.

## English

### Choose a profile and find a glyph

Choose a profile in the **Profile** field on the **Document** dock. The bundle includes a synthetic Latin profile and a minimal Cyrillic sample. The **Glyph Editor** tab lists profile keys; search by character or Unicode code point and use the coverage filters to find missing or incomplete glyphs. Bundled examples are read-only. Use only samples you own or are authorized to use. Use the profile save command in the editor to write your own revision as a `.hwprofile`; this leaves the sample untouched.

### Create a document and set the page

Enter or paste UTF-8 text in the **Document** dock. In Settings, choose A4, A5, Letter, or **Custom** page dimensions in millimeters, margins, line spacing, seed, and style settings. Page backgrounds can be blank, ruled, or grid with a separate page color. Select **Generate** to create the preview. **New variation** generates another artistic variation. Use the page controls above the canvas to navigate multipage output. Missing glyphs and layout problems appear in Diagnostics; blocking errors disable export.

### Edit glyphs and page placements

The Glyph Editor can add or change glyph variants, draw and edit path nodes, change metrics and style, and undo or redo edits. Saving the profile writes a new revision. The document preview remains frozen until you explicitly generate again. To make a local change to generated output, enable **Adjust placements**, select a glyph, and drag it within the page; placement moves have their own undo and redo commands.

### Save, reopen, and recover

Use **File → Save Project As…** for the first `.hwproject` save, then **Save Project** or **File → Open Project…**. A project contains its settings, resolved profile data, and frozen scene, so it can reopen without the original profile directory and does not generate again automatically. After restoring a recovery session, **Save Project** asks for a destination.

The app periodically writes a separate recovery file under user application data. On the next launch, choose **Recover** or **Discard**. Recovery does not overwrite a named project. When an explicit save replaces an existing project, the app creates or updates one adjacent `name.hwproject.bak` containing the previous bytes. First saves and recovery autosaves do not create this sidecar.

### Import a scanned template

In a scan-enabled build, choose **Tools → Create template sheet** to write a PDF and its adjacent `.hwtemplate` manifest. Print without scaling, fill the cells, and scan the pages. Then choose **Tools → Import scanned template…**, select the matching manifest, and add PNG, JPEG, or single-page TIFF images. Review the cell mapping and crop; correct the key/crop or explicitly skip a blank cell. Import appends a new variant by default; replacing an existing variant requires separate confirmation. The importer does not perform OCR or identify an author.

### Export

Export buttons are in Settings and the **File** menu. PDF includes every page. SVG and PNG export the selected page; PNG accepts 72–600 DPI. Choose the page background and destination. Replacing an existing file requires confirmation; cancelling leaves it unchanged. Exported documents retain the digital-artwork disclosure.

### Keyboard, accessibility, and limits

Primary actions are available in the **File**, **Edit**, **Profile**, **View**, and **Tools** menus. Qt shows the platform's standard open, save, undo, and close shortcuts. Controls expose accessible names, docks can be toggled through **View**, and long panels scroll. The **Русский/English** preference takes effect after restart.

The current profile-driven layout supports left-to-right Latin, Cyrillic, digits, and punctuation within profile coverage. Full RTL and complex Unicode typography are not supported. Do not use the app to imitate another person's handwriting or signature, or present digital output as an original handwritten document. M9 packaging has only been checked on arm64 macOS. The application source is licensed `GPL-3.0-or-later`; Qt module terms and package signing/notarization still need review, so the local package is not approved for distribution.
