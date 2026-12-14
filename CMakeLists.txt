cmake_minimum_required(VERSION 3.21)

project(QuickSHA256 VERSION 1.0.0 LANGUAGES C RC)

if(NOT WIN32)
    message(FATAL_ERROR "SHA-256 Shell Extension supports Windows only.")
endif()

if(NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
    message(FATAL_ERROR "Only x64 builds are supported. Configure with -A x64.")
endif()

set(CMAKE_C_STANDARD 17)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

option(SHA256_USE_SHA_NI "Use the SHA-NI build of the SHA256 submodule" OFF)
set(SHA256_SIGN_CERT "" CACHE FILEPATH "Optional PFX certificate for signing")
set(SHA256_SIGN_PASSWORD "" CACHE STRING "Optional PFX password")
set(SHA256_SIGN_TIMESTAMP "http://timestamp.digicert.com" CACHE STRING "Authenticode timestamp URL")

set(SHA256_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/SHA256")
if(NOT EXISTS "${SHA256_ROOT}/sha-256.h")
    message(FATAL_ERROR
        "The SHA256 submodule is missing. Run: git submodule update --init --recursive")
endif()

find_program(ML64_EXECUTABLE NAMES ml64 ml64.exe)
if(NOT ML64_EXECUTABLE)
    message(FATAL_ERROR
        "ml64.exe was not found. Configure from an x64 Native Tools Command Prompt "
        "or call vcvars64.bat first.")
endif()

if(NOT CMAKE_LINKER)
    message(FATAL_ERROR "link.exe was not found. Configure with the Visual Studio toolchain.")
endif()

set(SHA256_BUILD_DIR "${CMAKE_BINARY_DIR}/sha256")
set(SHA256_OBJECT "${SHA256_BUILD_DIR}/sha-256.obj")
set(SHA256_DLL "${SHA256_BUILD_DIR}/sha-256.dll")
set(SHA256_IMPLIB "${SHA256_BUILD_DIR}/sha-256.lib")
set(SHA256_EXTRA_FLAGS)
if(SHA256_USE_SHA_NI)
    list(APPEND SHA256_EXTRA_FLAGS "/DSHA256_USE_SHA_NI")
endif()

add_custom_command(
    OUTPUT "${SHA256_OBJECT}"
    COMMAND "${CMAKE_COMMAND}" -E make_directory "${SHA256_BUILD_DIR}"
    COMMAND "${ML64_EXECUTABLE}" /nologo /c /Cp ${SHA256_EXTRA_FLAGS}
            "/Fo${SHA256_OBJECT}" "${SHA256_ROOT}/windows/sha-256.asm"
    DEPENDS "${SHA256_ROOT}/windows/sha-256.asm"
    VERBATIM)

add_custom_command(
    OUTPUT "${SHA256_DLL}" "${SHA256_IMPLIB}"
    COMMAND "${CMAKE_LINKER}" /nologo /DLL /ENTRY:DllMain
            "/DEF:${SHA256_ROOT}/windows/sha-256.def"
            "/OUT:${SHA256_DLL}" "/IMPLIB:${SHA256_IMPLIB}"
            "${SHA256_OBJECT}"
    DEPENDS "${SHA256_OBJECT}" "${SHA256_ROOT}/windows/sha-256.def"
    VERBATIM)

add_custom_target(sha256_native_build DEPENDS "${SHA256_DLL}" "${SHA256_IMPLIB}")

add_library(sha256_native SHARED IMPORTED GLOBAL)
set_target_properties(sha256_native PROPERTIES
    IMPORTED_IMPLIB "${SHA256_IMPLIB}"
    IMPORTED_LOCATION "${SHA256_DLL}"
    INTERFACE_INCLUDE_DIRECTORIES "${SHA256_ROOT}")
add_dependencies(sha256_native sha256_native_build)

add_library(sha256_core STATIC
    src/sha256_adapter.c
    src/path_util.c
    src/hash_worker.c)

target_include_directories(sha256_core PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/src")
target_compile_definitions(sha256_core PUBLIC
    WIN32_LEAN_AND_MEAN UNICODE _UNICODE _WIN32_WINNT=0x0A00)
target_compile_options(sha256_core PRIVATE /W4 /utf-8)
target_link_libraries(sha256_core PUBLIC sha256_native user32)
add_dependencies(sha256_core sha256_native_build)

add_library(sha256shell SHARED
    src/dllmain.c
    src/class_factory.c
    src/shell_extension.c
    src/property_page.c
    src/clipboard.c
    src/guids.c
    src/exports.def
    resources/dialogs.rc
    resources/version.rc)

target_include_directories(sha256shell PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
    "${CMAKE_CURRENT_SOURCE_DIR}/resources")

target_compile_definitions(sha256shell PRIVATE
    WIN32_LEAN_AND_MEAN UNICODE _UNICODE _WIN32_WINNT=0x0A00)
target_compile_options(sha256shell PRIVATE /W4 /utf-8)
target_link_libraries(sha256shell PRIVATE
    sha256_core comctl32 shell32 ole32 uuid advapi32 user32 gdi32 uxtheme)
set_target_properties(sha256shell PROPERTIES
    OUTPUT_NAME "sha256shell"
    PREFIX "")

function(copy_native_runtime target)
    add_custom_command(TARGET ${target} POST_BUILD
        COMMAND "${CMAKE_COMMAND}" -E copy_if_different
                "${SHA256_DLL}" "$<TARGET_FILE_DIR:${target}>/sha-256.dll"
        VERBATIM)
    add_dependencies(${target} sha256_native_build)
endfunction()

copy_native_runtime(sha256shell)

# Self-contained MSI custom action that removes the shell registration on
# uninstall. It deliberately has no dependency on sha-256.dll so it can run
# even after the product DLLs are gone.
add_library(uninstall_ca SHARED
    src/uninstall_ca.c
    src/uninstall_ca.def)
target_compile_definitions(uninstall_ca PRIVATE
    WIN32_LEAN_AND_MEAN UNICODE _UNICODE _WIN32_WINNT=0x0A00)
target_compile_options(uninstall_ca PRIVATE /W4 /utf-8)
target_link_libraries(uninstall_ca PRIVATE advapi32)
set_target_properties(uninstall_ca PROPERTIES
    OUTPUT_NAME "uninstall_ca"
    PREFIX "")

enable_testing()

function(add_project_test name)
    add_executable(${name} ${ARGN} tests/test_util.c)
    target_include_directories(${name} PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src"
        "${CMAKE_CURRENT_SOURCE_DIR}/tests"
        "${CMAKE_CURRENT_SOURCE_DIR}/resources")
    target_compile_definitions(${name} PRIVATE
        WIN32_LEAN_AND_MEAN UNICODE _UNICODE _WIN32_WINNT=0x0A00)
    target_compile_options(${name} PRIVATE /W4 /utf-8)
endfunction()

add_project_test(test_sha256 tests/test_sha256.c)
target_link_libraries(test_sha256 PRIVATE sha256_core)
copy_native_runtime(test_sha256)
add_test(NAME sha256_adapter COMMAND test_sha256)

add_project_test(test_file_hash tests/test_file_hash.c)
target_link_libraries(test_file_hash PRIVATE sha256_core)
copy_native_runtime(test_file_hash)
add_test(NAME file_hash COMMAND test_file_hash)

add_project_test(test_worker tests/test_worker.c)
target_link_libraries(test_worker PRIVATE sha256_core)
copy_native_runtime(test_worker)
add_test(NAME hash_worker COMMAND test_worker)

add_project_test(test_com tests/test_com.c src/guids.c src/path_util.c)
target_link_libraries(test_com PRIVATE comctl32 shell32 ole32 uuid)
copy_native_runtime(test_com)
add_dependencies(test_com sha256shell)
add_test(NAME com_server COMMAND test_com $<TARGET_FILE:sha256shell>)

add_project_test(test_ui tests/test_ui.c src/guids.c src/path_util.c)
target_link_libraries(test_ui PRIVATE comctl32 shell32 ole32 uuid)
copy_native_runtime(test_ui)
add_dependencies(test_ui sha256shell)
add_test(NAME ui_page COMMAND test_ui $<TARGET_FILE:sha256shell>)
set_tests_properties(ui_page PROPERTIES SKIP_RETURN_CODE 77)

install(TARGETS sha256shell RUNTIME DESTINATION .)
install(FILES "${SHA256_DLL}" DESTINATION .)

find_program(WIX_EXECUTABLE NAMES wix wix.exe)
if(WIX_EXECUTABLE)
    set(WIX_PATH_VALUE "${WIX_EXECUTABLE}")
else()
    set(WIX_PATH_VALUE "")
endif()

set(SHA256_MSI_NAME "SHA256-Shell-Extension-${PROJECT_VERSION}-x64.msi")

add_custom_target(installer
    COMMAND "${CMAKE_COMMAND}" -E echo "Building ${SHA256_MSI_NAME}"
    COMMAND powershell -NoProfile -ExecutionPolicy Bypass
            -File "${CMAKE_CURRENT_SOURCE_DIR}/scripts/build-msi.ps1"
            -BuildDir "$<TARGET_FILE_DIR:sha256shell>"
            -OutputPath "${CMAKE_BINARY_DIR}/${SHA256_MSI_NAME}"
            -Version "${PROJECT_VERSION}"
            -WixPath "${WIX_PATH_VALUE}"
            -CertificatePath "${SHA256_SIGN_CERT}"
            -CertificatePassword "${SHA256_SIGN_PASSWORD}"
            -TimestampUrl "${SHA256_SIGN_TIMESTAMP}"
    DEPENDS sha256shell uninstall_ca
    BYPRODUCTS "${CMAKE_BINARY_DIR}/${SHA256_MSI_NAME}"
    VERBATIM)
