# QuickSHA256 — памятка для агента

## Актуализация backend (2026-12-14)

Субмодуль обновлён до `e635cbad878efa60a63e570ecc9750a412f43f1d`.
Нижеследующие сведения о старых пинах и выборе backend при сборке — исторические.
Теперь DLL содержит обе реализации и выбирает их при загрузке по CPU/ОС.
`int Sha256GetBackend(void)` потокобезопасен до `Sha256Init`, возвращает
`SHA256_BACKEND_SOFTWARE` (0) или `SHA256_BACKEND_SHA_NI` (1).
UI получает имя через `Sha256AdapterBackendName` и показывает его в EN/RU.
CMake-флаг `SHA256_USE_SHA_NI` оставлен только для совместимости и игнорируется.
Обе DLL необходимо обновлять вместе из-за нового обязательного экспорта.
Исходники субмодуля при этой интеграции не изменялись.

Репозиторий приложения `QuickSHA256` строится вокруг единственного git-субмодуля `SHA256` — потоковой библиотеки SHA-256 на ассемблере для Windows x64 и Linux x86-64. В корне пока нет кода приложения: только [.gitmodules](.gitmodules), пустой [.vscode/](.vscode/) и субмодуль.

Актуальный пин субмодуля: `f34a63b` (`master`). URL: `ssh://git@git.enso.pro:2222/StasEnso/SHA256.git`.

```sh
git submodule update --init --recursive
```

Содержимое субмодуля менять только при необходимости (это отдельный репозиторий). Артефакты сборки попадают в игнорируемые каталоги `build/`, `linux/build/`, `build-app/`.

## Публичный C API

Заголовок: [SHA256/sha-256.h](SHA256/sha-256.h). Один и тот же для Windows и Linux, C++-совместим (`extern "C"`).

```c
enum { SHA256_BLOCK_SIZE = 64, SHA256_DIGEST_SIZE = 32 };

typedef struct Sha256Context {
    uint32_t state[8];                 /* смещение 0,  32 байта */
    uint64_t total_bytes;              /* смещение 32,  8 байт  */
    uint8_t  tail[SHA256_BLOCK_SIZE];  /* смещение 40, 64 байта */
} Sha256Context;                       /* sizeof == 104, выравнивание 8 */

int Sha256Init(Sha256Context *context);
int Sha256Update(Sha256Context *context, const void *input, uint64_t size);
int Sha256Final(Sha256Context *context, uint8_t digest[SHA256_DIGEST_SIZE]);
```

Ключевое:

- Возврат: `0` — успех, `1` — неверные аргументы/состояние. Других кодов нет.
- Контекст выделяет вызывающий код; 104 байта на обеих платформах, в C#/Python удобно использовать `byte[104]`.
- `total_bytes` — не просто счётчик: старшие биты (61–63) заняты внутренними флагами фазы/финализации. Поля контекста нельзя читать/писать вручную.
- Суммарная длина сообщения должна быть `< 2^61` байт (проверяется с учётом переполнения).
- `Sha256Update`: `input == NULL` допустим только при `size == 0`. Вход можно переиспользовать сразу после возврата (полные блоки читаются напрямую, хвост копируется в контекст).
- `Sha256Final` пишет 32 байта дайджеста в стандартном порядке (hex — по 2 цифры на байт, например `ba7816bf...` для `abc`). После `Final` контекст финализирован: `Update`/`Final` возвращают `1` (даже `Update` с нулевой длиной), для нового сообщения нужен `Init`.
- `Sha256Init` работает и на финализированном контексте (сбрасывает состояние).
- Контекст и буферы входа/выхода не должны пересекаться.
- Ошибочные вызовы не меняют состояние и хеш (проверено тестами).
- Глобального изменяемого состояния нет, таблицы только константные: разные контексты можно обрабатывать параллельно из разных потоков. Один и тот же контекст одновременно использовать нельзя.

Матрица проверок (из тестов):

| Условие | Результат |
|---|---|
| `Init(NULL)` | 1 |
| `Init(ctx)` | 0, состояние сброшено |
| `Update(NULL, …)`, `Final(NULL, …)`, `Final(ctx, NULL)` | 1 |
| `Update(ctx, NULL, 0)` | 0 |
| `Update(ctx, NULL, n>0)` | 1 |
| `Update` при `total + n >= 2^61` или переполнении | 1 |
| `Update`/`Final` на финализированном контексте | 1 |
| любой отклонённый вызов | состояние/хеш не меняются |

## Платформы и сборки

Два варианта, выбор только на этапе сборки (без runtime-диспетчеризации):

| Вариант | Define | Требования при запуске |
|---|---|---|
| Software | — | x86-64 без специальных требований |
| SHA-NI | `SHA256_USE_SHA_NI` | SHA, SSSE3, SSE4.1, AVX, включая поддержку AVX ОС |

Публичный API и имена артефактов одинаковы. Для машин с неизвестным CPU использовать software-сборку: SHA-NI-бинарь на неподходящем CPU падает по illegal instruction.

Aртефакты и ABI:

| Платформа | Исходники | Результат | ABI |
|---|---|---|---|
| Windows x64 | MASM (`windows/`) | `sha-256.dll` + `sha-256.lib` | Windows x64: `RCX`, `RDX`, `R8` |
| Linux x86-64 | NASM (`linux/`) | `libsha256.so` | System V AMD64: `RDI`, `RSI`, `RDX` |

Windows:

- DLL не импортирует другие библиотеки; экспортирует `DllMain`, `Sha256Init`, `Sha256Update`, `Sha256Final` (см. [windows/sha-256.def](SHA256/windows/sha-256.def)).
- Тело функций — leaf-код без стека: нет `push/pop/call/enter/leave` и обращений к `rsp` (тесты это проверяют). `DllMain` возвращает `TRUE`.
- Сборка только x64; приложение линкуется с `sha-256.lib`, а `sha-256.dll` кладётся рядом с exe.

Linux:

- `libsha256.so` без динамических зависимостей, SONAME `libsha256.so`, version script [linux/sha-256.map](SHA256/linux/sha-256.map) экспортирует только три функции.
- Секция `.note.GNU-stack` помечена `noexec`.

## Команды сборки

### Windows (x64 Native Tools Command Prompt или предварительный `vcvars64.bat`)

Из каталога субмодуля `SHA256`:

```cmd
:: software
if not exist build\software mkdir build\software
ml64 /nologo /c /Cp /Fobuild\software\sha-256.obj windows\sha-256.asm
link /nologo /DLL /ENTRY:DllMain /DEF:windows\sha-256.def /OUT:build\software\sha-256.dll /IMPLIB:build\software\sha-256.lib build\software\sha-256.obj

:: SHA-NI
if not exist build\sha-ni mkdir build\sha-ni
ml64 /nologo /c /Cp /DSHA256_USE_SHA_NI /Fobuild\sha-ni\sha-256.obj windows\sha-256.asm
link /nologo /DLL /ENTRY:DllMain /DEF:windows\sha-256.def /OUT:build\sha-ni\sha-256.dll /IMPLIB:build\sha-ni\sha-256.lib build\sha-ni\sha-256.obj
```

`LNK4216` («экспортирована точка входа DllMain») — ожидаемое предупреждение, сборка при этом успешна.

### Linux

Нужны NASM, GNU Make, binutils `ld`, Python 3.9+ для тестов. Из каталога `SHA256`:

```sh
make            # linux/build/software/libsha256.so
make test
make sha-ni     # linux/build/sha-ni/libsha256.so
make test-sha-ni
```

Проверка CPU: `grep -m1 '^flags' /proc/cpuinfo` — нужны `sha_ni`, `ssse3`, `sse4_1`, `avx`.

## Интеграция

### C / C++

```c
#include "sha-256.h"
```

Windows: `#include`-каталог на `SHA256/`, линковать `sha-256.lib`, `sha-256.dll` рядом с exe.
Linux: `-I SHA256 -L <build-dir> -lsha256` (после входных файлов), `-Wl,-rpath,'$ORIGIN'` и `.so` рядом с бинарником.

CMake (Windows):

```cmake
set(SHA256_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/vendor/sha256")
add_library(sha256_native SHARED IMPORTED)
set_target_properties(sha256_native PROPERTIES
    IMPORTED_IMPLIB "${SHA256_ROOT}/sha-256.lib"
    IMPORTED_LOCATION "${SHA256_ROOT}/sha-256.dll"
    INTERFACE_INCLUDE_DIRECTORIES "${SHA256_ROOT}")
target_link_libraries(myapp PRIVATE sha256_native)
add_custom_command(TARGET myapp POST_BUILD
    COMMAND "${CMAKE_COMMAND}" -E copy_if_different
        "$<TARGET_FILE:sha256_native>" "$<TARGET_FILE_DIR:myapp>")
```

### C# / .NET

```csharp
[DllImport("sha-256.dll", ExactSpelling = true)]
static extern int Sha256Init([In, Out] byte[] context);          // byte[104]
[DllImport("sha-256.dll", ExactSpelling = true)]
static extern int Sha256Update([In, Out] byte[] context, IntPtr data, ulong size);
[DllImport("sha-256.dll", ExactSpelling = true)]
static extern int Sha256Final([In, Out] byte[] context, [Out] byte[] digest); // byte[32]
```

`ulong` соответствует `uint64_t`; `ExactSpelling = true` обязателен. DLL должна лежать рядом с exe. Пиннинг входного буфера (`GCHandle.Alloc(..., Pinned)`) либо `fixed` для передачи `IntPtr`.

### Python (ctypes)

```python
import ctypes as C

lib = C.CDLL(r"path/to/libsha256.so")  # или sha-256.dll
Context = C.c_uint64 * 13              # 104 байта, выравнивание 8
Digest = C.c_uint8 * 32
lib.Sha256Init.argtypes = [C.POINTER(Context)]
lib.Sha256Update.argtypes = [C.POINTER(Context), C.c_void_p, C.c_uint64]
lib.Sha256Final.argtypes = [C.POINTER(Context), C.POINTER(C.c_uint8)]
```

## Тесты

Из каталога `SHA256`:

```cmd
tests\run.cmd          :: software, Windows
tests\run.cmd sha-ni   :: SHA-NI, Windows
```

`tests\run.cmd` — обёртка, вызывает [windows/tests/run.cmd](SHA256/windows/tests/run.cmd). Требуются `ml64`, `dumpbin`, `link` и 64-битный `csc` из .NET Framework (`%SystemRoot%\Microsoft.NET\Framework64\v4.0.30319\csc.exe`). Тесты собирают DLL и ABI-пробу во временном каталоге и удаляют её.

Что покрывается:

- известные векторы из [tests/sha256-vectors.txt](SHA256/tests/sha256-vectors.txt): `empty`, `abc`, `padding56` (56 байт), `full-block` (64 байта `a`);
- разбиение входа на куски `MaxValue/8192`, `64`, `65`, `1` (включая границы блоков и хвоста);
- случайные длины 0–255 и 0–8191, сверка с `System.Security.Cryptography.SHA256` / `hashlib`;
- контракт ошибок из матрицы выше;
- ABI: callee-saved регистры, порядок аргументов, отсутствие обращений к стеку;
- Linux дополнительно: отсутствие лишних ELF-экспортов/зависимостей/`TEXTREL` и наличие/отсутствие `sha256rnds2` в соответствии с вариантом.

Известные дайджесты:

| Вход | SHA-256 |
|---|---|
| пусто | `e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855` |
| `abc` | `ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad` |
| 56 байт `abcdbcde…` (`padding56`) | `248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1` |
| 64 байта `a` (`full-block`) | `ffe054fe7ae0cb6dc65c3af9b61d5209f439851db43d0ba5997337df154668eb` |

## Состояние окружения (проверено)

- Windows, VS 2022 Build Tools 14.44.35207: `ml64`, `link`, `dumpbin`, `cl` доступны; `csc` есть по пути .NET Framework.
- `tests\run.cmd` и `tests\run.cmd sha-ni`: по 1296 проверок, оба успешно.
- Сборка DLL по документированным командам + C-клиент на примере из README: для `abc` выведено `ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad`.
- NASM не установлен, WSL-дистрибутива нет: Linux-сборка здесь не проверена; для неё нужны NASM/Make/binutils или WSL.
- Сборка примеров MSVC требует окружения `vcvars64.bat` (иначе нет `INCLUDE`/`LIB`). В cmd путь заголовков передавать как отдельный аргумент: `/I"путь"`.

## Карта файлов субмодуля

| Путь | Назначение |
|---|---|
| [SHA256/sha-256.h](SHA256/sha-256.h) | публичный заголовок и раскладка контекста |
| [SHA256/windows/sha-256.asm](SHA256/windows/sha-256.asm) | ядро MASM + API + `DllMain` |
| [SHA256/windows/sha-256.def](SHA256/windows/sha-256.def) | список экспортов DLL |
| [SHA256/windows/includes/](SHA256/windows/includes/) | справочные MASM include-файлы (`win64.inc`, `temphls.inc`), исходником не подключаются |
| [SHA256/linux/sha-256.asm](SHA256/linux/sha-256.asm) | ядро NASM + API |
| [SHA256/linux/sha-256.map](SHA256/linux/sha-256.map) | version script (экспорт только трёх функций) |
| [SHA256/Makefile](SHA256/Makefile), [SHA256/linux/Makefile](SHA256/linux/Makefile) | сборка/тесты Linux |
| [SHA256/tests/sha256-vectors.txt](SHA256/tests/sha256-vectors.txt) | общие тестовые векторы |
| [SHA256/tests/run.cmd](SHA256/tests/run.cmd) | обёртка тестов Windows |
| [SHA256/windows/tests/](SHA256/windows/tests/) | `run.cmd`, `abi.asm`, `Sha256Tests.cs` |
| [SHA256/linux/tests/](SHA256/linux/tests/) | `abi.asm`, `test_sha256.py` |
| [SHA256/README.md](SHA256/README.md), [SHA256/windows/README.md](SHA256/windows/README.md), [SHA256/linux/README.md](SHA256/linux/README.md) | документация, примеры интеграции |

## Чек-лист для будущих изменений

1. Не менять C ABI/заголовок без синхронного обновления обоих asm-файлов, `.def`/`.map`, тестов и README.
2. Любые изменения ядра проверять в обеих конфигурациях (software и SHA-NI) и на обеих платформах, где это возможно.
3. Приложение `QuickSHA256` собирать только под x64 и распространять `.dll`/`.so` вместе с ним.
4. Для переносимой поставки использовать software-сборку; SHA-NI включать только при гарантии поддержки CPU/ОС.
5. Артефакты и временные файлы держать в игнорируемых каталогах, не коммитить в субмодуль.

## Приложение QuickSHA256: реализация

Вокруг субмодуля `SHA256/` реализовано расширение оболочки: COM in-process server + вкладка свойств + потоковое хеширование + MSI. Исходники субмодуля не изменялись, пин `f34a63b` сохранён.

Ключевые файлы:

| Путь | Назначение |
|---|---|
| [CMakeLists.txt](CMakeLists.txt) | сборка DLL, тестов, imported-цель `sha256_native`, цель `installer` |
| [CMakePresets.json](CMakePresets.json) | пресеты VS 2022 x64, Debug/Release, SHA-NI, installer |
| [src/hash_worker.c](src/hash_worker.c) | `HashFileW` (1 MiB, 64-bit, отмена, file-change) и `HashJob` (поток + снимок + PostMessage) |
| [src/property_page.c](src/property_page.c) | диалог вкладки, состояния, сравнение, копирование, пересчёт, отмена |
| [src/shell_extension.c](src/shell_extension.c) | `IShellExtInit`/`IShellPropSheetExt`, отбор ровно одного обычного файла |
| [src/dllmain.c](src/dllmain.c) | `DllGetClassObject`, `DllCanUnloadNow`, `DllRegisterServer`/`Unregister` |
| [resources/dialogs.rc](resources/dialogs.rc) | EN/RU диалоги, строки, `#pragma code_page(65001)` |
| [installer/product.wxs](installer/product.wxs) | WiX v4 schema (сборка с WiX 7.0.1), per-machine, 64-bit registry, MajorUpgrade |
| [tests/test_ui.c](tests/test_ui.c) | реальные modeless property sheet для двух файлов одновременно |

CLSID: `{8D3C8759-014A-44A3-AC2B-CF1ECB71599B}`. Артефакт: `sha256shell.dll` + `sha-256.dll`; MSI: `SHA256-Shell-Extension-1.0.0-x64.msi`.

### Команды

```powershell
cmake --preset vs2022-x64
cmake --build --preset release
ctest --preset release
cmake --build --preset installer
```

SHA-NI: `vs2022-x64-sha-ni`, `release-sha-ni`, `ctest --preset release-sha-ni`.
Debug: `cmake --build --preset debug`, `ctest --preset debug`.
Скрипты: `scripts/build.ps1` (DLL/тесты), `scripts/build-msi.ps1` (WiX/подпись).
`build-msi.ps1` определяет версию выбранного WiX и требует UI extension точно той же версии в локальном или глобальном кеше; автоматической загрузки нет. Допускаются стабильные CLI 4–7, но не заявляется проверка всех релизов. Текущая прямая сборка из готовых DLL проверена с 7.0.1; `wix msi validate` оставляет ICE61 (намеренные same-version upgrades). В custom UI явно заданы события кнопки OK для `BrowseDlg`. Namespace v4 сохраняется. CMake в текущем окружении не найден; интерактивная установка с WiX 7 не проверена.

Опционально >4 ГБ: `$env:SHA256_TEST_LARGE_FILE='1'; .\build\Release\test_file_hash.exe`.

### Важные находки

- В `WM_INITDIALOG` property sheet-страницы `lParam` — это указатель на `PROPSHEETPAGEW`, а не на пользовательский `lParam`. Контекст брать из `((PROPSHEETPAGEW*)lParam)->lParam`.
- `GWLP_USERDATA` и `DWLP_USER` в диалоге страницы использует оболочка/COMCTL32. Свой `PageContext` хранить через `SetPropW(...)` и удалять `RemovePropW` в `WM_NCDESTROY`.
- `CreatePropertySheetPageW` создаёт диалог страницы сразу: `WM_INITDIALOG` приходит до возврата из `AddPages`, поэтому `PROPSHEETPAGEW` должен быть полностью заполнен до вызова.
- Прогресс/скорость обновлять из рабочего потока только через снимок под `CRITICAL_SECTION` + `PostMessageW` (не чаще 100 мс).
- `DllCanUnloadNow` должен учитывать не только COM-объекты, но и `HashWorkerCount()`.
- Статическая CRT: `dumpbin /dependents` не должен показывать `VCRUNTIME*`/`MSVCP*`.
- `InitCommonControlsEx` в этой среде возвращает FALSE, но классы `msctls_progress32`/`SysTabControl32` работают; для проверки прогресса надёжнее `PBM_SETPOS`/`PBM_GETPOS`, а не `PBM_GETRANGE`.
- `wix msi validate` проходит; таблицу `Registry` удобнее проверять через `wix msi decompile`, т.к. `Key`/`Name` — зарезервированные слова в MSI SQL.
- Полная установка MSI требует прав администратора; административная (`msiexec /a`) работает без них и проверяет payload.

### Проверено

- Release, Debug, Release-SHA-NI: 5/5 CTest в каждой конфигурации.
- `ui_page`: два параллельных property sheet, вкладка `SHA-256`, дайджесты `abc` и 64×`a`, сравнение без учёта регистра, несовпадение, неверный формат, копирование, пересчёт, закрытие, `DllCanUnloadNow == S_OK`.
- `SHA256_TEST_LARGE_FILE=1`: 370 проверок, 5 GiB разреженный файл, дайджест совпал с `hashlib`.
- MSI: WiX 4.0.4, `wix msi validate` exit 0, административная установка извлекла обе DLL; `ALLUSERS=1`, 64-битный компонент (`Attributes=256`), все ключи реестра на месте.
- Экспорты DLL: `DllCanUnloadNow`, `DllGetClassObject`, `DllRegisterServer`, `DllUnregisterServer`; лишних зависимостей нет.

### Не проверено автоматически

Реальный Explorer, установка/обновление/удаление MSI через HKLM, сетевые и съёмные носители, DPI 200%, файлы в сотни гигабайт, цифровая подпись (нет сертификата). Чек-лист — в [README.md](README.md).

