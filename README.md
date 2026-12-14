# SHA-256 Shell Extension (QuickSHA256)

Нативное расширение оболочки Windows для вычисления и проверки SHA-256 файлов. Добавляет вкладку **SHA-256** в стандартное окно свойств файла.

Проект написан на C17 с использованием Win32 API и COM. Сторонние GUI-фреймворки, .NET, ATL/MFC и сторонние криптографические библиотеки не используются. Алгоритм SHA-256 берётся из git-субмодуля [SHA256](SHA256/README.md) и не дублируется в основном коде.

## Возможности

- вкладка «SHA-256» в свойствах любого обычного файла (не каталога, не диска и не виртуального объекта);
- вычисление начинается только при первом переходе на вкладку (`PSN_SETACTIVE`) и не повторяется при переключении вкладок;
- потоковое чтение файла буфером 1 MiB и хеширование без загрузки файла в память;
- отдельный рабочий поток, кооперативная отмена, `CancelSynchronousIo` для зависшего ввода-вывода;
- обновление прогресса не чаще 10 раз в секунду, отображение процента и скорости чтения;
- проверка эталонной суммы: регистр не важен, некорректный формат подсвечивается отдельно;
- обнаружение изменения файла во время вычисления (размер, время изменения, file ID, признак удаления);
- поддержка пустых файлов, файлов больше 4 ГБ, длинных путей, Unicode, сетевых и съёмных носителей;
- русский и английский интерфейс через ресурсы Win32 (выбор по языку пользователя);
- несколько одновременно открытых окон свойств имеют независимые контексты;
- статическая CRT: Visual C++ Redistributable не требуется;
- MSI-установщик с декларативными записями реестра и обновлением предыдущих версий.

## Состав репозитория

```text
.
├── CMakeLists.txt
├── CMakePresets.json
├── README.md
├── .gitignore
├── .gitmodules
├── agents.md
│
├── SHA256/                 git-субмодуль, пин f34a63b
│
├── src/
│   ├── dllmain.c           DllMain, DllGetClassObject, DllCanUnloadNow, регистрация
│   ├── exports.def
│   ├── class_factory.c/.h
│   ├── shell_extension.c/.h
│   ├── property_page.c/.h
│   ├── hash_worker.c/.h    потоковое хеширование и рабочий поток
│   ├── sha256_adapter.c/.h адаптер публичного API субмодуля
│   ├── path_util.c/.h      длинные пути и проверка обычного файла
│   ├── clipboard.c/.h
│   ├── guids.c/.h          постоянный CLSID
│   ├── uninstall_ca.c/.def self-contained Custom Action очистки реестра при удалении
│   └── module_state.h
│
├── resources/
│   ├── resource.h
│   ├── dialogs.rc          диалоги и строки (EN/RU)
│   └── version.rc
│
├── installer/
│   ├── product.wxs         WiX 4 (пакет, файлы, реестр)
│   ├── ui.wxs              WiX 4 (пользовательский интерфейс)
│   └── license.rtf         «кошачья» лицензия
│
├── scripts/
│   ├── build.ps1
│   └── build-msi.ps1
│
└── tests/
    ├── test_sha256.c
    ├── test_file_hash.c
    ├── test_worker.c
    ├── test_com.c
    ├── test_ui.c
    ├── test_util.c/.h
```

Субмодуль уже подключён в каталоге `SHA256/` (пин `f34a63b`). Путь `external/sha256` из исходного ТЗ не используется, чтобы не дублировать субмодуль и не ломать существующую привязку репозитория. Исходники субмодуля не изменялись.

## Архитектура

### COM-сервер

`sha256shell.dll` — внутрипроцессный COM-сервер с моделью потоков **Apartment**. Экспортируются:

- `DllGetClassObject`;
- `DllCanUnloadNow`;
- `DllRegisterServer` / `DllUnregisterServer` (только для отладки и ручной регистрации; MSI их не вызывает).

Реализованы на чистом C интерфейсы `IUnknown`, `IClassFactory`, `IShellExtInit`, `IShellPropSheetExt`. Для каждого экземпляра расширения хранится путь к файлу; глобального изменяемого состояния для пути, хеша или прогресса нет.

`IShellExtInit::Initialize` принимает только `CF_HDROP` с ровно одним обычным файлом. Каталоги, диски, виртуальные объекты и множественный выбор отклоняются, поэтому вкладка для них не появляется.

`IShellPropSheetExt::AddPages` создаёт `PROPSHEETPAGEW` с диалогом из ресурсов DLL. В `WM_INITDIALOG` контекст страницы сохраняется через `SetPropW` (слоты `GWLP_USERDATA`/`DWLP_USER` принадлежат оболочке). Контекст извлекается из `PROPSHEETPAGEW::lParam`, который Windows передаёт в `WM_INITDIALOG`.

### Рабочий поток и UI

При первом `PSN_SETACTIVE` создаётся объект `HashJob` и поток `CreateThread`. Поток не обращается к элементам UI: он обновляет снимок состояния под критической секцией и отправляет `PostMessageW` в окно страницы.

- Буфер чтения: `HASH_BUFFER_SIZE` = 1 MiB.
- Прогресс публикуется не чаще одного раза в 100 мс.
- Отмена: событие + `InterlockedExchange` + `CancelSynchronousIo` для потока.
- Закрытие страницы: отмена, отсоединение HWND, освобождение ссылки страницы; ожидание потока не выполняется.
- `DllCanUnloadNow` возвращает `S_OK` только когда нет COM-объектов и активных рабочих потоков (`HashWorkerCount()`).
- `TerminateThread` не используется.
- Счётчики ссылок и число рабочих потоков защищены `Interlocked*`.

### SHA-256

Публичный API субмодуля обёрнут в [src/sha256_adapter.c](src/sha256_adapter.c). Используется потоковый контракт:

1. `Sha256Init`;
2. `Sha256Update` для каждого прочитанного блока;
3. `Sha256Final`.

Суммарная длина сообщения должна быть меньше 2^61 байт; более крупные файлы отклоняются с отдельным сообщением. Контекст — 104 байта, выделяется вызывающим кодом.

### Обнаружение изменений файла

До и после чтения снимаются доступные признаки:

- размер (`FILE_STANDARD_INFO`/`GetFileSizeEx`);
- `LastWriteTime` (`FILE_BASIC_INFO`);
- `FILE_ID_INFO` (том и идентификатор файла), если файловая система поддерживает;
- `DeletePending`.

Если файл изменился, сумма всё равно показывается, но статус явно сообщает, что результат не является достоверной суммой исходного состояния. Сравнение с эталоном в этом состоянии не выдаёт «совпадает/не совпадает».

## Требования

- Windows 10 или Windows 11, x64;
- Visual Studio 2022 Build Tools с рабочей нагрузкой «Desktop development with C++» (MSVC, MASM `ml64`, Windows SDK);
- CMake 3.21 или новее;
- PowerShell 5.1 или новее;
- WiX Toolset и `WixToolset.UI.wixext` той же версии — только для MSI; текущая проверенная версия — **7.0.1** (подробнее ниже);
- Python 3.9+ — только для дополнительных проверок/сравнения (не требуется для сборки и CTest).

Сборка DLL и тестов не требует WiX.

## Клонирование

```powershell
git clone ssh://git@git.enso.pro:2222/StasEnso/QuickSHA256.git
cd QuickSHA256
git submodule update --init --recursive
```

Зафиксированный коммит субмодуля: `f34a63b` (`master`).

## Сборка

### Через CMake Presets

```powershell
cmake --preset vs2022-x64
cmake --build --preset release
ctest --preset release
```

Debug:

```powershell
cmake --build --preset debug
ctest --preset debug
```

SHA-NI (только для CPU с SHA, SSSE3, SSE4.1 и AVX, включая поддержку AVX ОС):

```powershell
cmake --preset vs2022-x64-sha-ni
cmake --build --preset release-sha-ni
ctest --preset release-sha-ni
```

### Явные команды

```powershell
cmake -S . -B build -G "Visual Studio 17 2022" -A x64
cmake --build build --config Release
ctest --test-dir build -C Release --output-on-failure
```

Артефакты:

- `build/sha256/sha-256.dll`, `build/sha256/sha-256.lib` — библиотека субмодуля;
- `build/Release/sha256shell.dll` — расширение;
- `build/Release/sha-256.dll` — копия библиотеки рядом с расширением;
- `build/Release/*.exe` — тесты.

Для SHA-NI добавьте `-DSHA256_USE_SHA_NI=ON`. Обе сборки имеют одинаковый C API и имена файлов, но SHA-NI-бинарь падает по illegal instruction на неподдерживаемом CPU. Для распространения на неизвестные машины используйте software-сборку.

Скрипт-обёртка:

```powershell
powershell -ExecutionPolicy Bypass -File scripts\build.ps1 -Configuration Release -RunTests
powershell -ExecutionPolicy Bypass -File scripts\build.ps1 -Configuration Release -ShaNi -RunTests
```

CRT статическая (`MultiThreaded` / `MultiThreadedDebug`). Проверка:

```cmd
dumpbin /nologo /dependents build\Release\sha256shell.dll
```

В зависимостях не должно быть `VCRUNTIME*.dll` или `MSVCP*.dll`.

## Тесты

CTest содержит пять тестов:

| Тест | Что проверяет |
|---|---|
| `sha256_adapter` | векторы SHA-256, разбиение на куски, контракт ошибок, hex-сравнение |
| `file_hash` | пустой файл, `abc`, миллион `a`, границы буфера, Unicode, длинные пути, отмена, изменение файла, ошибки, опционально 5 GiB |
| `hash_worker` | асинхронный поток, завершение, отмена, ошибки, счётчик рабочих потоков |
| `com_server` | фабрика классов, `IShellExtInit`, `IShellPropSheetExt`, отказ для каталогов и нескольких файлов, ресурсы, экспорты, выгрузка DLL |
| `ui_page` | реальные modeless property sheet для двух файлов одновременно, вкладка `SHA-256`, контролы, хеши, сравнение, копирование, пересчёт, закрытие, выгрузка |

Запуск:

```powershell
ctest --test-dir build -C Release --output-on-failure
```

Опциональная проверка файла больше 4 ГБ (создаётся разреженный файл 5 GiB из нулей):

```powershell
$env:SHA256_TEST_LARGE_FILE = '1'
.\build\Release\test_file_hash.exe
Remove-Item Env:SHA256_TEST_LARGE_FILE
```

Ожидаемый дайджест 5 GiB нулей:

```text
7f06c62352aebd8125b2a1841e2b9e1ffcbed602f381c3dcb3200200e383d1d5
```

Ручные интеграционные проверки (требуют интерактивного Explorer и, для установки, прав администратора):

1. `regsvr32` или MSI, затем открыть свойства обычного файла — появилась вкладка `SHA-256`;
2. при открытии свойств вычисление не началось; после перехода на вкладку — началось;
3. повторное переключение вкладок не перезапускает вычисление;
4. большой файл: прогресс, процент и скорость обновляются, UI Explorer не зависает;
5. закрыть окно во время вычисления — Explorer не блокируется, DLL остаётся загруженной до завершения потока;
6. открыть свойства двух разных файлов — обе вкладки работают независимо;
7. «Пересчитать» даёт тот же результат, «Отмена» останавливает вычисление;
8. эталон: совпадение, несовпадение, некорректный формат, регистр не важен;
9. недоступный файл/сетевой ресурс: понятная ошибка, без падения Explorer;
10. установка, обновление, восстановление и удаление MSI; после удаления вкладки нет (может потребоваться перезапуск Explorer).

Сравнение с системными средствами:

```powershell
Get-FileHash -Algorithm SHA256 .\file.bin
certutil -hashfile .\file.bin SHA256
```

Дайджест в интерфейсе — 64 hex-символа в нижнем регистре.

## MSI-установщик

Скрипт определяет версию выбранного `wix` через `--version` и передаёт `WixToolset.UI.wixext/<версия>` явно, без привязки к 4.0.4. Суффикс метаданных сборки (например, `+642f1a0`) не входит в версию расширения. Допускаются стабильные CLI WiX 4–7; это не гарантия совместимости каждой версии: текущая сборка проверена с **7.0.1**, исторические проверки с 4.0.4 перечислены ниже. Предварительные релизы и будущие major-версии требуют отдельной проверки и отклоняются.

Пример первоначальной установки (если WiX ещё не установлен):

```powershell
dotnet tool install --global wix --version 7.0.1
wix --version
wix extension add -g WixToolset.UI.wixext/7.0.1
```

Если WiX уже установлен, переустанавливать его не нужно: установите расширение **точно той же версии**, используя тот же исполняемый файл. Скрипт проверяет локальный и глобальный кеши расширений в текущем рабочем каталоге, не скачивает пакеты и при отсутствии расширения выводит готовую команду установки. Только явно запущенная команда `extension add` обращается к источнику пакетов.

Поиск инструмента: `-WixPath`, затем `PATH`, затем `%USERPROFILE%\.dotnet\tools\wix.exe`. Неверный явный `-WixPath` вызывает ошибку, а не переключение на другой WiX. Прямая сборка из готовых DLL:

```powershell
.\scripts\build-msi.ps1 -BuildDir .\build\Release -OutputPath .\build\QuickSHA256.msi -WixPath 'C:\Program Files\WiX Toolset v7.0\bin\wix.exe'
```

Исходники сохраняют namespace `http://wixtoolset.org/schemas/v4/wxs`: WiX 7.0.1 принимает его, заменять `v4` на `v7` не нужно. Пользовательский UI использует диалоги и `WixUIValidatePath_X64` из UI extension; совместимость этих символов нужно проверять при обновлении WiX. Сборка и `wix msi validate` с 7.0.1 проверены; остаётся предупреждение ICE61 из-за намеренного `AllowSameVersionUpgrades="yes"`. Интерактивная установка, обновление и удаление с этой версией автоматически не проверялись.

Исходники: [installer/product.wxs](installer/product.wxs) (пакет, файлы, реестр) и [installer/ui.wxs](installer/ui.wxs) (пользовательский интерфейс), лицензия — [installer/license.rtf](installer/license.rtf).

Сборка:

```powershell
cmake --build build --config Release --target installer
```

Результат:

```text
build\SHA256-Shell-Extension-1.0.0-x64.msi
```

Установщик:

- устанавливает `sha256shell.dll` и `sha-256.dll` в `Program Files\SHA256 Shell Extension`;
- использует 64-битное представление реестра (компонент `Bitness="always64"`);
- регистрирует COM-сервер и Property Sheet Handler декларативно, без `regsvr32`;
- на удалении дополнительно запускает self-contained Custom Action `CleanupShellRegistration`, который безусловно удаляет ключи CLSID, PropertySheetHandlers и Approved — в том числе записи, оставшиеся от предыдущих ревизий с другим `Guid` компонента или от ручного `regsvr32`;
- создаёт запись в списке установленных приложений;
- поддерживает repair, обновление предыдущих версий (`MajorUpgrade`), тихую установку и удаление;
- при обновлении удаляет и предыдущую ревизию **с той же версией** (`AllowSameVersionUpgrades="yes"`) — сборки одной версии корректно заменяют друг друга;
- использует постоянные `ProductCode`, `UpgradeCode`; `Guid` компонента меняется при изменении состава компонента, чтобы MSI не считал компонент общим между ревизиями;
- задаёт `MSIRESTARTMANAGERCONTROL=DisableShutdown`, чтобы не завершать принудительно Explorer; Windows Installer/Restart Manager отложит замену занятого файла до перезапуска.

Интерактивный мастер (тексты на русском, codepage 1251):

- первый шаг — выбор действия: **Установить / Обновить** или **Удалить** (удаление доступно, когда программа уже установлена);
- лицензионное соглашение — «Соглашение об использовании и поглаживании» (кошачья лицензия из [installer/license.rtf](installer/license.rtf));
- выбор папки установки со стандартным диалогом обзора и проверкой пути;
- экран готовности и индикатор хода с отдельными заголовками для установки и удаления.

Регистрируемые ключи:

```text
HKLM\Software\Classes\CLSID\{8D3C8759-014A-44A3-AC2B-CF1ECB71599B}\InprocServer32
HKLM\Software\Classes\*\shellex\PropertySheetHandlers\{8D3C8759-014A-44A3-AC2B-CF1ECB71599B}
HKLM\Software\Microsoft\Windows\CurrentVersion\Shell Extensions\Approved
```

`ThreadingModel = Apartment`.

CLSID: `{8D3C8759-014A-44A3-AC2B-CF1ECB71599B}`.

### Установка и удаление

Интерактивно (первый запуск MSI — мастер с выбором действия, лицензией и папкой установки):

```powershell
msiexec /i build\SHA256-Shell-Extension-1.0.0-x64.msi
```

Тихо:

```powershell
msiexec /i build\SHA256-Shell-Extension-1.0.0-x64.msi /qn
msiexec /x build\SHA256-Shell-Extension-1.0.0-x64.msi /qn
```

Удалить программу можно также из мастера: запустите MSI и на первом шаге выберите **Удалить**, либо через «Программы и компоненты».

Кнопка **Удалить** в мастере доступна, когда уже установлен именно этот `ProductCode`. Если на машине осталась предыдущая ревизия с другим `ProductCode`, не нужно удалять её вручную: запустите мастер и выберите **Установить / Обновить** — `MajorUpgrade` найдёт её по `UpgradeCode` и удалит автоматически (в том числе ревизию с той же версией `1.0.0`).

Требуются права администратора (per-machine, HKLM).

### Цифровая подпись

Подпись опциональна. Без сертификата собирается неподписанный пакет.

```powershell
powershell -ExecutionPolicy Bypass -File scripts\build-msi.ps1 `
  -BuildDir build\Release `
  -OutputPath build\SHA256-Shell-Extension-1.0.0-x64.msi `
  -CertificatePath C:\certs\codesign.pfx `
  -CertificatePassword "<password>" `
  -TimestampUrl http://timestamp.digicert.com
```

Скрипт подписывает обе DLL перед упаковкой и MSI после сборки. Или задайте CMake-переменные `SHA256_SIGN_CERT`, `SHA256_SIGN_PASSWORD`, `SHA256_SIGN_TIMESTAMP` при конфигурации и используйте цель `installer`.

## Ручная регистрация для отладки

Только для отладочной машины, не для MSI-установки:

```cmd
regsvr32 /s build\Release\sha256shell.dll
regsvr32 /s /u build\Release\sha256shell.dll
```

`DllRegisterServer` пишет те же ключи, что и MSI, в 64-битное представление HKLM. Требуются права администратора.

## Ограничения и известные особенности

- Только Windows 10/11 x64. Linux-сборка субмодуля в приложении не используется.
- Software-сборка — для любых x86-64; SHA-NI — только на подходящем CPU/ОС.
- Максимальная длина сообщения SHA-256 — меньше 2^61 байт; файлы больше отклоняются.
- Изменение файла определяется по доступным метаданным. На некоторых сетевых ФС `FILE_ID_INFO` недоступен; тогда используются размер и время изменения.
- Интерфейс использует диалоговые единицы (DLU) и системный шрифт, поэтому масштабируется при 100–200% DPI. Динамическая смена DPI между мониторами дополнительно зависит от property sheet оболочки; шрифт дайджеста пересоздаётся по `WM_DPICHANGED`.
- Язык интерфейса выбирается по `GetUserDefaultUILanguage()`: русский или английский. Ресурсы обоих языков встроены в DLL.
- Приложение не делает сетевых запросов, не собирает телеметрию, не устанавливает службы и не имеет фоновых процессов.
- `LNK4216` при сборке `sha-256.dll` — ожидаемое предупреждение субмодуля об экспорте `DllMain`.

## Фактически выполненные проверки

Выполнено на Windows 10 x64, VS 2022 Build Tools 14.44.35207, CMake 3.30.7, WiX 4.0.4:

- Release, Debug и Release-SHA-NI: сборка без ошибок; по 5/5 тестов CTest прошли в каждой конфигурации;
- `ui_page`: два реальных property sheet одновременно, вкладка `SHA-256`, корректные дайджесты `abc` и 64×`a`, сравнение без учёта регистра, несовпадение, некорректный формат, копирование в буфер, пересчёт, закрытие и выгрузка DLL;
- `test_file_hash` с `SHA256_TEST_LARGE_FILE=1`: 370 проверок, разреженный файл 5 GiB, дайджест совпал с эталоном;
- `dumpbin /dependents`: у `sha256shell.dll` нет зависимостей от `VCRUNTIME*.dll`/`MSVCP*.dll`; `sha-256.dll` не имеет зависимостей;
- экспорты `sha256shell.dll`: `DllCanUnloadNow`, `DllGetClassObject`, `DllRegisterServer`, `DllUnregisterServer`;
- MSI собран, `wix msi validate` завершился успешно; административная установка (`msiexec /a`) извлекла обе DLL; таблицы MSI подтверждают `ALLUSERS=1`, 64-битный компонент (`Attributes=256`), файлы, CLSID, InprocServer32, ThreadingModel, PropertySheetHandlers и Approved;
- таблица `Upgrade` содержит строку с `VersionMax=1.0.0` включительно (`AllowSameVersionUpgrades`), поэтому `RemoveExistingProducts` (последовательность 1401, до установки файлов) удаляет и предыдущую ревизию той же версии; deferred Custom Action `CleanupShellRegistration` (тип 3137, `Impersonate=no`) запланирован перед `RemoveFiles` при `REMOVE="ALL"` и безусловно удаляет регистрацию оболочки;
- в MSI присутствует пользовательский UI (мастер на русском, codepage 1251): выбор «Установить / Обновить» или «Удалить», лицензионное соглашение с «кошачьей» лицензией (встроенный RTF), выбор папки установки с обзором и проверкой пути, отдельные заголовки хода установки и удаления;
- цифровая подпись не проверялась: сертификат не предоставлен;
- интерактивная проверка в настоящем Explorer, установка/обновление/удаление MSI через HKLM, сетевые/съёмные носители, DPI 200% и файлы в сотни гигабайт автоматически не выполнялись — для них приведён ручной чек-лист выше.
