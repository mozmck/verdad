cmake_minimum_required(VERSION 3.16)

# Must be set before project(). 10.15 is the first release with
# std::filesystem. Ignored on other platforms.
set(CMAKE_OSX_DEPLOYMENT_TARGET "10.15" CACHE STRING
    "Minimum macOS version to target")

project(Verdad VERSION 0.9.6 LANGUAGES CXX)

include(GNUInstallDirs)
include(CTest)

if(NOT CMAKE_CONFIGURATION_TYPES AND NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
    set_property(CACHE CMAKE_BUILD_TYPE PROPERTY STRINGS
        "Debug" "Release" "RelWithDebInfo" "MinSizeRel")
endif()

# Multi-config generators choose the configuration at build time. Make an
# unqualified Ninja Multi-Config build match the single-config Release default;
# explicit --config selections (including Debug) still take precedence. All
# vendored libraries added below are then built with that same configuration.
if(CMAKE_GENERATOR STREQUAL "Ninja Multi-Config")
    if(NOT CMAKE_DEFAULT_BUILD_TYPE)
        set(CMAKE_DEFAULT_BUILD_TYPE Release CACHE STRING
            "Default Ninja Multi-Config build type")
    endif()
    if(NOT CMAKE_DEFAULT_CONFIGS)
        set(CMAKE_DEFAULT_CONFIGS Release CACHE STRING
            "Default Ninja Multi-Config target configurations")
    endif()
endif()

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# --- Build speed: ccache (local only, see AGENTS.md for upstream build instructions) ---
find_program(CCACHE_PROGRAM ccache)
if(CCACHE_PROGRAM)
    set(CMAKE_C_COMPILER_LAUNCHER   "${CCACHE_PROGRAM}")
    set(CMAKE_CXX_COMPILER_LAUNCHER "${CCACHE_PROGRAM}")
    message(STATUS "ccache found: ${CCACHE_PROGRAM}")
endif()

# On Windows with MSVC, align Verdad, FLTK, litehtml, and vcpkg static
# dependencies on the static CRT (/MT). FLTK otherwise resets itself to /MD
# inside its own CMake options.
if(MSVC)
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
    set(FLTK_MSVC_RUNTIME_DLL OFF CACHE BOOL
        "Use the static MSVC runtime for FLTK" FORCE)
endif()

# Add cmake module path
list(APPEND CMAKE_MODULE_PATH "${CMAKE_SOURCE_DIR}/cmake")

# --- Dependencies ---

# Vendored submodules
if(NOT EXISTS "${CMAKE_SOURCE_DIR}/libs/fltk/CMakeLists.txt")
    message(FATAL_ERROR
        "FLTK submodule not found. Run: git submodule update --init --recursive")
endif()

if(NOT EXISTS "${CMAKE_SOURCE_DIR}/libs/litehtml/CMakeLists.txt")
    message(FATAL_ERROR
        "litehtml submodule not found. Run: git submodule update --init --recursive")
endif()

# FLTK (vendored)
set(FLTK_BUILD_SHARED_LIBS OFF CACHE BOOL "Build shared FLTK libraries" FORCE)
set(FLTK_BUILD_TEST OFF CACHE BOOL "Build FLTK test programs" FORCE)
set(FLTK_BUILD_EXAMPLES OFF CACHE BOOL "Build FLTK examples" FORCE)
set(FLTK_BUILD_FLUID OFF CACHE BOOL "Build FLUID" FORCE)
set(FLTK_BUILD_FLTK_OPTIONS OFF CACHE BOOL "Build fltk-options" FORCE)
set(FLTK_BUILD_FORMS OFF CACHE BOOL "Build the forms compatibility library" FORCE)
set(FLTK_BUILD_GL OFF CACHE BOOL "Build the OpenGL FLTK library" FORCE)
set(FLTK_OPTION_PRINT_SUPPORT OFF CACHE BOOL "Enable FLTK print support" FORCE)
set(FLTK_BACKEND_WAYLAND OFF CACHE BOOL "Enable FLTK Wayland backend" FORCE)
if(UNIX AND NOT APPLE)
    # FLTK's Pango text backend is X11-only and provides font fallback for
    # non-Latin scripts in FLTK widgets. macOS uses Core Text and Windows uses
    # GDI font linking/fallback natively.
    find_package(PkgConfig REQUIRED)
    pkg_check_modules(VERDAD_PANGO REQUIRED pangoxft pangocairo cairo)
    set(FLTK_USE_PANGO ON CACHE BOOL "Use Pango for FLTK text rendering" FORCE)
else()
    set(FLTK_USE_PANGO OFF CACHE BOOL "Use Pango for FLTK text rendering" FORCE)
endif()
set(FLTK_GRAPHICS_CAIRO OFF CACHE BOOL "Use Cairo for FLTK drawing" FORCE)
set(FLTK_USE_SYSTEM_LIBJPEG OFF CACHE BOOL "Use system libjpeg" FORCE)
set(FLTK_USE_SYSTEM_LIBPNG OFF CACHE BOOL "Use system libpng" FORCE)
set(FLTK_USE_SYSTEM_ZLIB OFF CACHE BOOL "Use system zlib" FORCE)
add_subdirectory(libs/fltk)

# SWORD library (vendored and built statically from libs/sword)
set(VERDAD_SWORD_SOURCE_DIR "${CMAKE_SOURCE_DIR}/libs/sword"
    CACHE PATH "SWORD source tree")
set(VERDAD_SWORD_BINARY_DIR "${CMAKE_BINARY_DIR}/libs/sword"
    CACHE PATH "SWORD build tree")
if(NOT EXISTS "${VERDAD_SWORD_SOURCE_DIR}/CMakeLists.txt")
    message(FATAL_ERROR
        "SWORD submodule not found. Run: git submodule update --init --recursive")
endif()
set(VERDAD_SWORD_INCLUDE_DIRS
    "${VERDAD_SWORD_SOURCE_DIR}/include"
    "${VERDAD_SWORD_BINARY_DIR}/include")

find_path(VERDAD_SWORD_SHARE_DIR
    NAMES locales.d
    HINTS
        ${VERDAD_SWORD_SOURCE_DIR}
    PATHS
        /usr/share/sword
        /usr/local/share/sword
        /opt/homebrew/share/sword
)

find_file(VERDAD_SWORD_GLOBALS_CONF
    NAMES globals.conf
    PATH_SUFFIXES mods.d
    HINTS
        ${VERDAD_SWORD_SHARE_DIR}
        ${VERDAD_SWORD_SOURCE_DIR}/samples
)

# The Linux packages carry their own ICU because the ICU C++ ABI is tied to
# the major version and distros ship incompatible major versions.
if(UNIX AND NOT APPLE)
    find_package(ICU COMPONENTS data i18n io uc REQUIRED)
    set(VERDAD_ICU_LIBRARIES
        "${ICU_DATA_LIBRARY}"
        "${ICU_I18N_LIBRARY}"
        "${ICU_IO_LIBRARY}"
        "${ICU_UC_LIBRARY}"
    )
    configure_file(
        "${CMAKE_SOURCE_DIR}/cmake/InstallBundledRuntime.cmake.in"
        "${CMAKE_BINARY_DIR}/InstallBundledRuntime.cmake"
        @ONLY
    )
endif()

# SQLite3 (FTS5 search index)
# vcpkg installs sqlite3 under the 'unofficial-sqlite3' cmake package name.
if(WIN32)
    find_package(unofficial-sqlite3 CONFIG REQUIRED)
    if(NOT TARGET SQLite::SQLite3)
        add_library(SQLite::SQLite3 ALIAS unofficial::sqlite3::sqlite3)
    endif()
else()
    find_package(SQLite3 REQUIRED)
endif()

# litehtml (built as submodule)
set(LITEHTML_BUILD_TESTING OFF CACHE BOOL "Disable litehtml tests")
set(LITEHTML_ENABLE_LINT OFF CACHE BOOL "Disable litehtml clang-tidy")
add_subdirectory(libs/litehtml)

# Threads (all platforms)
find_package(Threads REQUIRED)

# zlib (metadata archive validation)
find_package(ZLIB REQUIRED)

# libcurl (HTTP transport)
find_package(CURL REQUIRED)

# OpenSSL (test HTTPS server only)
if(BUILD_TESTING AND NOT WIN32)
    find_package(OpenSSL)
endif()

# --- Source files ---
set(SOURCES
    src/main.cpp
    src/app/VerdadApp.cpp
    src/app/PlatformPaths.cpp
    src/import/ImportedModuleManager.cpp
    src/project/AgreedWords.cpp
    src/project/AiServices.cpp
    src/project/ChatClient.cpp
    src/project/Digest.cpp
    src/project/Drafter.cpp
    src/project/DraftLog.cpp
    src/project/DraftText.cpp
    src/project/FileUtils.cpp
    src/project/GreekSource.cpp
    src/project/HttpRequest.cpp
    src/project/Json.cpp
    src/project/ProjectDatabase.cpp
    src/project/ProjectFolder.cpp
    src/project/ProjectRecord.cpp
    src/project/Reviewer.cpp
    src/project/ReviewServer.cpp
    src/project/VerseState.cpp
    src/project/ZipFile.cpp
    src/sword/ApprovedBible.cpp
    src/sword/Capitals.cpp
    src/sword/HttpTransport.cpp
    src/sword/LanguageNames.cpp
    src/sword/ModuleCatalog.cpp
    src/sword/ModuleInstallManager.cpp
    src/sword/ModuleInstaller.cpp
    src/sword/ModuleListing.cpp
    src/sword/ModuleSourceConfig.cpp
    src/sword/ModuleSourceList.cpp
    src/sword/ScriptureLink.cpp
    src/sword/ScriptureReference.cpp
    src/sword/SourceRefresh.cpp
    src/sword/SwordManager.cpp
    src/sword/SwordPaths.cpp
    src/sword/TransferErrors.cpp
    src/search/SearchIndexer.cpp
    src/search/SearchSnippet.cpp
    src/search/SemanticSearch.cpp
    src/search/SmartSearch.cpp
    src/search/TopicSearch.cpp
    src/reading/ReadingPlanGenerator.cpp
    src/reading/ReadingPlanManager.cpp
    src/reading/ReadingPlanUtils.cpp
    src/tags/TagManager.cpp
    src/translation/MorphologyProvider.cpp
    src/translation/SqliteMorphologyProvider.cpp
    src/translation/TranslationNormalization.cpp
    src/translation/WikDictManager.cpp
    src/ui/MainWindow.cpp
    src/ui/AgreedWordsWindow.cpp
    src/ui/AiSettingsDialog.cpp
    src/ui/DraftLogWindow.cpp
    src/ui/DraftWindow.cpp
    src/ui/ReviewPanel.cpp
    src/ui/TranslationWorkspace.cpp
    src/ui/BibleBookChoice.cpp
    src/ui/FileDialogs.cpp
    src/ui/FilterInput.cpp
    src/ui/FilterableChoiceWidget.cpp
    src/ui/WebReviewDialog.cpp
    src/ui/WordingInput.cpp
    src/ui/WindowSizeKeeper.cpp
    src/ui/WrappingChoice.cpp
    src/ui/WrappingInputChoice.cpp
    src/ui/StyledTabs.cpp
    src/ui/BidiLayout.cpp
    src/ui/TextBoundary.cpp
    src/ui/ListTable.cpp
    src/ui/ModuleManagerDialog.cpp
    src/ui/ModuleSourcesDialog.cpp
    src/ui/HtmlWidget.cpp
    src/ui/HtmlEditorWidget.cpp
    src/ui/MonthCalendarWidget.cpp
    src/ui/ReadingPlanEditorDialog.cpp
    src/ui/LabelFit.cpp
    src/ui/LeftPane.cpp
    src/ui/BiblePane.cpp
    src/ui/RightPane.cpp
    src/ui/SearchPanel.cpp
    src/ui/ModulePanel.cpp
    src/ui/TagColors.cpp
    src/ui/TagPanel.cpp
    src/ui/VerseContext.cpp
)

set(HEADERS
    src/app/VerdadApp.h
    src/app/PerfTrace.h
    src/app/PlatformPaths.h
    src/import/ImportedModuleManager.h
    src/project/AgreedWords.h
    src/project/AiServices.h
    src/project/ChatClient.h
    src/project/Digest.h
    src/project/Drafter.h
    src/project/DraftLog.h
    src/project/DraftText.h
    src/project/FileUtils.h
    src/project/GreekSource.h
    src/project/HttpRequest.h
    src/project/Json.h
    src/project/ProjectDatabase.h
    src/project/ProjectFolder.h
    src/project/ProjectRecord.h
    src/project/Reviewer.h
    src/project/ReviewServer.h
    src/project/SqliteStatement.h
    src/project/VerseState.h
    src/project/ZipFile.h
    src/sword/ApprovedBible.h
    src/sword/Capitals.h
    src/sword/HttpTransport.h
    src/sword/LanguageNames.h
    src/sword/ModuleCatalog.h
    src/sword/ModuleInstallManager.h
    src/sword/ModuleInstaller.h
    src/sword/ModuleListing.h
    src/sword/ModuleSourceConfig.h
    src/sword/ModuleSourceList.h
    src/sword/ScriptureLink.h
    src/sword/ScriptureReference.h
    src/sword/SourceRefresh.h
    src/sword/SwordManager.h
    src/sword/SwordPaths.h
    src/sword/TransferErrors.h
    src/sword/SwordText.h
    src/search/SearchIndexer.h
    src/search/SearchSnippet.h
    src/search/SemanticSearch.h
    src/search/SmartSearch.h
    src/search/TopicSearch.h
    src/reading/DateUtils.h
    src/reading/ReadingPlanGenerator.h
    src/reading/ReadingPlanManager.h
    src/reading/ReadingPlanUtils.h
    src/tags/TagManager.h
    src/translation/MorphologyProvider.h
    src/translation/SqliteMorphologyProvider.h
    src/translation/TranslationNormalization.h
    src/translation/WikDictManager.h
    src/ui/MainWindow.h
    src/ui/AgreedWordsWindow.h
    src/ui/AiSettingsDialog.h
    src/ui/DraftLogWindow.h
    src/ui/DraftWindow.h
    src/ui/ReviewPanel.h
    src/ui/TranslationWorkspace.h
    src/ui/BibleBookChoice.h
    src/ui/FileDialogs.h
    src/ui/FilterInput.h
    src/ui/FilterableChoiceWidget.h
    src/ui/TextInput.h
    src/ui/WebReviewDialog.h
    src/ui/WordingInput.h
    src/ui/WindowSizeKeeper.h
    src/ui/WrappingChoice.h
    src/ui/WrappingInputChoice.h
    src/ui/StyledTabs.h
    src/ui/BidiLayout.h
    src/ui/TextBoundary.h
    src/ui/ListTable.h
    src/ui/ModuleManagerDialog.h
    src/ui/ModuleSourcesDialog.h
    src/ui/HtmlWidget.h
    src/ui/HtmlStylesheet.h
    src/ui/HtmlEditorWidget.h
    src/ui/MonthCalendarWidget.h
    src/ui/ReadingPlanEditorDialog.h
    src/ui/LabelFit.h
    src/ui/LeftPane.h
    src/ui/BiblePane.h
    src/ui/DailyWorkspaceState.h
    src/ui/RightPane.h
    src/ui/SearchPanel.h
    src/ui/ModulePanel.h
    src/ui/TagColors.h
    src/ui/TagPanel.h
    src/ui/ChoicePopupUtils.h
    src/ui/UiFontUtils.h
    src/ui/VerseReferenceSort.h
    src/ui/VerseListCopyMenu.h
    src/ui/VerseContext.h
)

if(APPLE)
    list(APPEND SOURCES src/ui/MacMouseTracking.mm)
    list(APPEND HEADERS src/ui/MacMouseTracking.h)
endif()

# The texts in the language of the user, and the names of the books of the Bible. Nearly
# every source file asks for texts, so all programs and tests below are linked with it.
add_library(verdad-texts STATIC
    src/app/BookNames.cpp
    src/app/BookNames.h
    src/app/Translations.cpp
    src/app/Translations.h
    src/project/UnicodeText.cpp
    src/project/UnicodeText.h
)
target_include_directories(verdad-texts PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(APPLE)
    target_link_libraries(verdad-texts PUBLIC "-framework CoreFoundation")
endif()
link_libraries(verdad-texts)

# --- Executable ---
add_executable(verdad ${SOURCES} ${HEADERS})

add_executable(verdad-bench
    src/bench_main.cpp
    src/app/PlatformPaths.cpp
    src/import/ImportedModuleManager.cpp
    src/sword/Capitals.cpp
    src/sword/ScriptureLink.cpp
    src/sword/ScriptureReference.cpp
    src/sword/SwordManager.cpp
    src/sword/SwordPaths.cpp
    src/search/SearchSnippet.cpp
    src/ui/BidiLayout.cpp
    src/ui/TextBoundary.cpp
    src/ui/HtmlWidget.cpp
)

if(UNIX AND NOT APPLE)
    # The bundled ICU libraries live next to the executable's private
    # library directory. Use DT_RPATH rather than DT_RUNPATH so the bundled
    # libraries can also resolve each other (RUNPATH is not inherited).
    set_target_properties(verdad PROPERTIES
        INSTALL_RPATH "$ORIGIN/../${CMAKE_INSTALL_LIBDIR}/verdad"
    )
    target_link_options(verdad PRIVATE "-Wl,--disable-new-dtags")
endif()

if(WIN32)
    set_target_properties(verdad PROPERTIES WIN32_EXECUTABLE TRUE)
    # Prevent windows.h from defining min/max macros that conflict with std::min/std::max
    target_compile_definitions(verdad PRIVATE NOMINMAX)
    target_compile_definitions(verdad-bench PRIVATE NOMINMAX)
endif()

target_include_directories(verdad PRIVATE
    ${CMAKE_BINARY_DIR}/generated
    ${CMAKE_SOURCE_DIR}/src
    ${VERDAD_SWORD_INCLUDE_DIRS}
)

target_include_directories(verdad-bench PRIVATE
    ${CMAKE_BINARY_DIR}/generated
    ${CMAKE_SOURCE_DIR}/src
    ${VERDAD_SWORD_INCLUDE_DIRS}
)

# Link libraries
target_link_libraries(verdad PRIVATE
    fltk::images
    CURL::libcurl
    sword_static
    SQLite::SQLite3
    litehtml
    Threads::Threads
    ZLIB::ZLIB
)

target_link_libraries(verdad-bench PRIVATE
    fltk::images
    CURL::libcurl
    sword_static
    SQLite::SQLite3
    litehtml
    Threads::Threads
)

target_compile_definitions(verdad-bench PRIVATE VERDAD_NO_APP_FONT_LOOKUP)

if(BUILD_TESTING)
    add_executable(verdad-sword-text-tests tests/SwordTextTests.cpp)
    target_include_directories(verdad-sword-text-tests PRIVATE
        ${CMAKE_SOURCE_DIR}/src
        ${VERDAD_SWORD_INCLUDE_DIRS}
    )
    target_link_libraries(verdad-sword-text-tests PRIVATE sword_static)
    add_test(NAME sword-text-compatibility COMMAND verdad-sword-text-tests)

    if(UNIX)
        add_executable(verdad-gloss-tests
            tests/GlossTests.cpp
            src/app/PlatformPaths.cpp
            src/import/ImportedModuleManager.cpp
            src/search/SearchSnippet.cpp
            src/sword/Capitals.cpp
            src/sword/ScriptureLink.cpp
            src/sword/ScriptureReference.cpp
            src/sword/SwordManager.cpp
            src/sword/SwordPaths.cpp
        )
        target_include_directories(verdad-gloss-tests PRIVATE
            ${CMAKE_SOURCE_DIR}/src
            ${VERDAD_SWORD_INCLUDE_DIRS}
        )
        target_link_libraries(verdad-gloss-tests PRIVATE
            sword_static
            SQLite::SQLite3
        )
        add_test(NAME bible-glosses COMMAND verdad-gloss-tests)
    endif()

    add_executable(verdad-module-manager-tests
        tests/ModuleManagerTests.cpp
        src/sword/ModuleInstallManager.cpp
        src/sword/ModuleSourceConfig.cpp
        src/sword/HttpTransport.cpp
    )
    target_include_directories(verdad-module-manager-tests PRIVATE
        ${CMAKE_SOURCE_DIR}/src
        ${VERDAD_SWORD_INCLUDE_DIRS}
    )
    target_compile_definitions(verdad-module-manager-tests PRIVATE
        VERDAD_SHIPPED_MASTER_REPO_LIST_PATH="${CMAKE_SOURCE_DIR}/data/masterRepoList.conf"
    )
    target_link_libraries(verdad-module-manager-tests PRIVATE
        ZLIB::ZLIB
        CURL::libcurl
        sword_static
    )
    if(WIN32)
        target_compile_definitions(verdad-module-manager-tests PRIVATE NOMINMAX)
    endif()
    add_test(NAME module-manager COMMAND verdad-module-manager-tests)

    add_executable(verdad-module-list-tests
        tests/ModuleListTests.cpp
        src/app/PlatformPaths.cpp
        src/search/SmartSearch.cpp
        src/sword/HttpTransport.cpp
        src/sword/LanguageNames.cpp
        src/sword/ModuleCatalog.cpp
        src/sword/ModuleInstallManager.cpp
        src/sword/ModuleInstaller.cpp
        src/sword/ModuleListing.cpp
        src/sword/ModuleSourceConfig.cpp
        src/sword/ModuleSourceList.cpp
        src/sword/SwordPaths.cpp
        src/sword/TransferErrors.cpp
    )
    target_include_directories(verdad-module-list-tests PRIVATE
        ${CMAKE_SOURCE_DIR}/src
        ${VERDAD_SWORD_INCLUDE_DIRS}
    )
    target_link_libraries(verdad-module-list-tests PRIVATE
        ZLIB::ZLIB
        CURL::libcurl
        sword_static
    )
    if(WIN32)
        target_compile_definitions(verdad-module-list-tests PRIVATE NOMINMAX)
    endif()
    add_test(NAME module-list COMMAND verdad-module-list-tests)

    if(UNIX)
        add_executable(verdad-entry-markup-tests
            tests/EntryMarkupTests.cpp
            src/app/PlatformPaths.cpp
            src/import/ImportedModuleManager.cpp
            src/search/SearchSnippet.cpp
            src/sword/Capitals.cpp
            src/sword/ScriptureLink.cpp
            src/sword/ScriptureReference.cpp
            src/sword/SwordManager.cpp
            src/sword/SwordPaths.cpp
        )
        target_include_directories(verdad-entry-markup-tests PRIVATE
            ${CMAKE_SOURCE_DIR}/src
            ${VERDAD_SWORD_INCLUDE_DIRS}
        )
        target_link_libraries(verdad-entry-markup-tests PRIVATE
            sword_static
            SQLite::SQLite3
        )
        add_test(NAME entry-markup COMMAND verdad-entry-markup-tests)
    endif()

    if(NOT WIN32 AND OpenSSL_FOUND)
        add_executable(verdad-http-transport-tests
            tests/HttpTransportTests.cpp
            src/sword/HttpTransport.cpp
        )
        target_include_directories(verdad-http-transport-tests PRIVATE
            ${CMAKE_SOURCE_DIR}/src
            ${VERDAD_SWORD_INCLUDE_DIRS}
        )
        target_link_libraries(verdad-http-transport-tests PRIVATE
            CURL::libcurl
            OpenSSL::SSL
            OpenSSL::Crypto
            ZLIB::ZLIB
            sword_static
            Threads::Threads
        )
        add_test(NAME http-transport COMMAND verdad-http-transport-tests)

        add_executable(verdad-transport-integration-tests
            tests/TransportIntegrationTests.cpp
            src/sword/ModuleInstallManager.cpp
            src/sword/ModuleSourceConfig.cpp
            src/sword/HttpTransport.cpp
        )
        target_include_directories(verdad-transport-integration-tests PRIVATE
            ${CMAKE_SOURCE_DIR}/src
            ${VERDAD_SWORD_INCLUDE_DIRS}
        )
        target_link_libraries(verdad-transport-integration-tests PRIVATE
            ZLIB::ZLIB
            CURL::libcurl
            OpenSSL::SSL
            OpenSSL::Crypto
            sword_static
            Threads::Threads
        )
        if(WIN32)
            target_compile_definitions(verdad-transport-integration-tests PRIVATE NOMINMAX)
        endif()
        add_test(NAME transport-integration COMMAND verdad-transport-integration-tests)
    endif()

    add_executable(verdad-html-layout-tests tests/HtmlLayoutTests.cpp)
    target_include_directories(verdad-html-layout-tests PRIVATE ${CMAKE_SOURCE_DIR}/src)
    target_link_libraries(verdad-html-layout-tests PRIVATE litehtml)
    add_test(NAME html-layout COMMAND verdad-html-layout-tests)

    find_package(Threads REQUIRED)
    if(UNIX)
        add_executable(verdad-fake-semantic-worker
            tests/FakeSemanticWorker.cpp)
        set(VERDAD_FAKE_SEMANTIC_PACK_DIR
            "${CMAKE_CURRENT_BINARY_DIR}/tests/fake-semantic-pack")
        add_custom_command(
            OUTPUT "${VERDAD_FAKE_SEMANTIC_PACK_DIR}/manifest.conf"
            COMMAND ${CMAKE_COMMAND}
                    -DWORKER=$<TARGET_FILE:verdad-fake-semantic-worker>
                    -DOUTPUT_DIR=${VERDAD_FAKE_SEMANTIC_PACK_DIR}
                    -P ${CMAKE_SOURCE_DIR}/cmake/CreateFakeSemanticPack.cmake
            DEPENDS
                verdad-fake-semantic-worker
                ${CMAKE_SOURCE_DIR}/cmake/CreateFakeSemanticPack.cmake
            VERBATIM)
        add_custom_target(verdad-fake-semantic-pack
            DEPENDS "${VERDAD_FAKE_SEMANTIC_PACK_DIR}/manifest.conf")
    endif()
    add_executable(verdad-search-tests
        tests/SearchTests.cpp
        src/search/SearchIndexer.cpp
        src/search/SearchSnippet.cpp
        src/search/SemanticSearch.cpp
        src/search/SmartSearch.cpp
        src/search/TopicSearch.cpp
        src/import/ImportedModuleManager.cpp
        src/sword/SwordPaths.cpp
        src/app/PlatformPaths.cpp
    )
    target_include_directories(verdad-search-tests PRIVATE
        ${CMAKE_SOURCE_DIR}/src
        ${VERDAD_SWORD_INCLUDE_DIRS}
    )
    target_link_libraries(verdad-search-tests PRIVATE
        sword_static
        SQLite::SQLite3
        Threads::Threads
    )
    if(UNIX)
        add_dependencies(verdad-search-tests verdad-fake-semantic-pack)
        target_compile_definitions(verdad-search-tests PRIVATE
            VERDAD_FAKE_SEMANTIC_WORKER_PATH="$<TARGET_FILE:verdad-fake-semantic-worker>"
            VERDAD_FAKE_SEMANTIC_PACK_PATH="${VERDAD_FAKE_SEMANTIC_PACK_DIR}")
    endif()
    if(WIN32)
        target_compile_definitions(verdad-search-tests PRIVATE NOMINMAX)
    endif()
    add_test(NAME search-regressions COMMAND verdad-search-tests)

    get_target_property(SCRIPTURE_TEST_SOURCES verdad-bench SOURCES)
    list(REMOVE_ITEM SCRIPTURE_TEST_SOURCES src/bench_main.cpp)
    add_executable(verdad-scripture-tests
        tests/ScriptureReferenceTests.cpp
        src/reading/ReadingPlanGenerator.cpp
        src/reading/ReadingPlanUtils.cpp
        ${SCRIPTURE_TEST_SOURCES}
    )
    target_include_directories(verdad-scripture-tests PRIVATE
        $<TARGET_PROPERTY:verdad-bench,INCLUDE_DIRECTORIES>
    )
    target_link_libraries(verdad-scripture-tests PRIVATE
        $<TARGET_PROPERTY:verdad-bench,LINK_LIBRARIES>
    )
    target_compile_definitions(verdad-scripture-tests PRIVATE
        $<TARGET_PROPERTY:verdad-bench,COMPILE_DEFINITIONS>
    )
    add_test(
        NAME scripture-references
        COMMAND verdad-scripture-tests ${CMAKE_SOURCE_DIR}/data/lang
    )

    add_executable(verdad-morphology-tests
        tests/MorphologyTests.cpp
        src/translation/MorphologyProvider.cpp
        src/translation/SqliteMorphologyProvider.cpp
        src/translation/TranslationNormalization.cpp
        src/translation/WikDictManager.cpp
    )
    target_include_directories(verdad-morphology-tests PRIVATE
        ${CMAKE_SOURCE_DIR}/src
    )
    target_link_libraries(verdad-morphology-tests PRIVATE
        fltk::fltk
        SQLite::SQLite3
    )
    if(WIN32)
        target_compile_definitions(verdad-morphology-tests PRIVATE NOMINMAX)
    endif()
    add_test(NAME morphology-provider COMMAND verdad-morphology-tests)

    add_executable(verdad-text-boundary-tests
        tests/TextBoundaryTests.cpp
        src/ui/BidiLayout.cpp
        src/ui/TextBoundary.cpp
    )
    target_include_directories(verdad-text-boundary-tests PRIVATE
        ${CMAKE_SOURCE_DIR}/src
    )
    target_link_libraries(verdad-text-boundary-tests PRIVATE fltk::fltk)
    if(WIN32)
        target_compile_definitions(verdad-text-boundary-tests PRIVATE NOMINMAX)
    endif()
    add_test(NAME text-boundary COMMAND verdad-text-boundary-tests)

    add_executable(verdad-tag-tests
        tests/TagManagerTests.cpp
        src/tags/TagManager.cpp
    )
    target_include_directories(verdad-tag-tests PRIVATE
        ${CMAKE_SOURCE_DIR}/src
    )
    target_link_libraries(verdad-tag-tests PRIVATE
        SQLite::SQLite3
    )
    if(WIN32)
        target_compile_definitions(verdad-tag-tests PRIVATE NOMINMAX)
    endif()
    add_test(NAME tag-manager COMMAND verdad-tag-tests ${CMAKE_SOURCE_DIR}/data/lang)

    add_executable(verdad-project-tests
        tests/ProjectDatabaseTests.cpp
        src/project/Digest.cpp
        src/project/GreekSource.cpp
        src/project/Json.cpp
        src/project/ProjectDatabase.cpp
        src/project/ProjectRecord.cpp
        src/project/VerseState.cpp
    )
    target_include_directories(verdad-project-tests PRIVATE
        ${CMAKE_SOURCE_DIR}/src
    )
    target_link_libraries(verdad-project-tests PRIVATE
        SQLite::SQLite3
    )
    if(WIN32)
        target_compile_definitions(verdad-project-tests PRIVATE NOMINMAX)
    endif()
    add_test(NAME project-database COMMAND verdad-project-tests)

    add_executable(verdad-project-folder-tests
        tests/ProjectFolderTests.cpp
        src/project/Digest.cpp
        src/project/FileUtils.cpp
        src/project/Json.cpp
        src/project/ProjectDatabase.cpp
        src/project/ProjectFolder.cpp
        src/project/ProjectRecord.cpp
        src/project/VerseState.cpp
        src/project/ZipFile.cpp
    )
    target_include_directories(verdad-project-folder-tests PRIVATE
        ${CMAKE_SOURCE_DIR}/src
    )
    target_link_libraries(verdad-project-folder-tests PRIVATE
        SQLite::SQLite3
        Threads::Threads
        ZLIB::ZLIB
    )
    if(WIN32)
        target_compile_definitions(verdad-project-folder-tests PRIVATE NOMINMAX)
    endif()
    add_test(NAME project-folder COMMAND verdad-project-folder-tests)

    add_executable(verdad-review-tests
        tests/ReviewTests.cpp
        src/project/AgreedWords.cpp
        src/project/Digest.cpp
        src/project/DraftText.cpp
        src/project/GreekSource.cpp
        src/project/Json.cpp
        src/project/ProjectDatabase.cpp
        src/project/ProjectRecord.cpp
        src/project/Reviewer.cpp
        src/project/VerseState.cpp
    )
    target_include_directories(verdad-review-tests PRIVATE
        ${CMAKE_SOURCE_DIR}/src
    )
    target_link_libraries(verdad-review-tests PRIVATE
        SQLite::SQLite3
    )
    if(WIN32)
        target_compile_definitions(verdad-review-tests PRIVATE NOMINMAX)
    endif()
    add_test(NAME translation-review COMMAND verdad-review-tests)

    add_executable(verdad-approved-bible-tests
        tests/ApprovedBibleTests.cpp
        src/project/Digest.cpp
        src/project/FileUtils.cpp
        src/sword/ApprovedBible.cpp
    )
    target_include_directories(verdad-approved-bible-tests PRIVATE
        ${CMAKE_SOURCE_DIR}/src
        ${VERDAD_SWORD_INCLUDE_DIRS}
    )
    target_link_libraries(verdad-approved-bible-tests PRIVATE sword_static)
    if(WIN32)
        target_compile_definitions(verdad-approved-bible-tests PRIVATE NOMINMAX)
    endif()
    add_test(NAME approved-bible COMMAND verdad-approved-bible-tests)

    add_executable(verdad-drafting-tests
        tests/DraftingTests.cpp
        src/project/AgreedWords.cpp
        src/project/AiServices.cpp
        src/project/ChatClient.cpp
        src/project/Digest.cpp
        src/project/Drafter.cpp
        src/project/DraftLog.cpp
        src/project/DraftText.cpp
        src/project/FileUtils.cpp
        src/project/GreekSource.cpp
        src/project/HttpRequest.cpp
        src/project/Json.cpp
        src/project/ProjectDatabase.cpp
        src/project/ProjectRecord.cpp
        src/project/Reviewer.cpp
        src/project/VerseState.cpp
    )
    target_include_directories(verdad-drafting-tests PRIVATE
        ${CMAKE_SOURCE_DIR}/src
    )
    target_link_libraries(verdad-drafting-tests PRIVATE
        SQLite::SQLite3
        CURL::libcurl
    )
    if(NOT WIN32 AND OpenSSL_FOUND)
        target_compile_definitions(verdad-drafting-tests PRIVATE VERDAD_TEST_HTTP)
        target_link_libraries(verdad-drafting-tests PRIVATE
            OpenSSL::SSL
            OpenSSL::Crypto
            Threads::Threads
        )
    endif()
    if(WIN32)
        target_compile_definitions(verdad-drafting-tests PRIVATE NOMINMAX)
    endif()
    add_test(NAME ai-drafting COMMAND verdad-drafting-tests)

    add_executable(verdad-translation-tests
        tests/TranslationsTests.cpp
        src/project/Digest.cpp
        src/project/DraftText.cpp
        src/project/GreekSource.cpp
        src/project/Json.cpp
        src/sword/LanguageNames.cpp
    )
    target_include_directories(verdad-translation-tests PRIVATE
        ${CMAKE_SOURCE_DIR}/src
    )
    target_link_libraries(verdad-translation-tests PRIVATE SQLite::SQLite3)
    add_test(
        NAME translations
        COMMAND verdad-translation-tests ${CMAKE_SOURCE_DIR}/data/lang
    )

    add_executable(verdad-book-name-tests tests/BookNamesTests.cpp)
    target_include_directories(verdad-book-name-tests PRIVATE
        ${CMAKE_SOURCE_DIR}/src
        ${VERDAD_SWORD_INCLUDE_DIRS}
    )
    target_link_libraries(verdad-book-name-tests PRIVATE sword_static)
    add_test(
        NAME book-names
        COMMAND verdad-book-name-tests ${CMAKE_SOURCE_DIR}/data/lang
    )

    # The server of the review page is tested with PHP, if it is installed.
    find_program(VERDAD_PHP php)
    set(VERDAD_PHP_WORKS 1)
    if(VERDAD_PHP AND NOT WIN32)
        execute_process(
            COMMAND ${VERDAD_PHP} -r
                    "exit(PHP_VERSION_ID >= 80100 && extension_loaded('pdo_sqlite') && extension_loaded('intl') ? 0 : 1);"
            RESULT_VARIABLE VERDAD_PHP_WORKS
            OUTPUT_QUIET ERROR_QUIET
        )
    endif()
    if(VERDAD_PHP_WORKS EQUAL 0)
        add_executable(verdad-review-server-tests
            tests/ReviewServerTests.cpp
            src/project/AiServices.cpp
            src/project/Digest.cpp
            src/project/DraftText.cpp
            src/project/FileUtils.cpp
            src/project/GreekSource.cpp
            src/project/HttpRequest.cpp
            src/project/Json.cpp
            src/project/ProjectDatabase.cpp
            src/project/ProjectRecord.cpp
            src/project/Reviewer.cpp
            src/project/ReviewServer.cpp
            src/project/VerseState.cpp
            src/project/ZipFile.cpp
        )
        target_compile_definitions(verdad-review-server-tests PRIVATE
            VERDAD_PHP="${VERDAD_PHP}"
            VERDAD_REVIEW_PAGE="${CMAKE_SOURCE_DIR}/web/review"
        )
        target_include_directories(verdad-review-server-tests PRIVATE
            ${CMAKE_SOURCE_DIR}/src
        )
        target_link_libraries(verdad-review-server-tests PRIVATE
            SQLite::SQLite3
            CURL::libcurl
            ZLIB::ZLIB
            Threads::Threads
        )
        add_test(NAME review-server COMMAND verdad-review-server-tests)
    endif()

    find_package(Python3 COMPONENTS Interpreter)
    if(Python3_Interpreter_FOUND)
        add_test(
            NAME spanish-morphology-importer
            COMMAND ${Python3_EXECUTABLE}
                    ${CMAKE_SOURCE_DIR}/tests/test_import_apertium_spanish_morphology.py
        )
        add_test(
            NAME german-morphology-importer
            COMMAND ${Python3_EXECUTABLE}
                    ${CMAKE_SOURCE_DIR}/tests/test_import_apertium_german_morphology.py
        )
        add_test(
            NAME greek-source-importer
            COMMAND ${Python3_EXECUTABLE}
                    ${CMAKE_SOURCE_DIR}/tests/test_import_greek_source_text.py
        )
        add_test(
            NAME hebrew-verb-codes
            COMMAND ${Python3_EXECUTABLE}
                    ${CMAKE_SOURCE_DIR}/tests/test_build_hebrew_verb_codes.py
        )
        add_test(
            NAME publish-modules
            COMMAND ${Python3_EXECUTABLE}
                    ${CMAKE_SOURCE_DIR}/tests/test_publish_modules.py
        )
        add_test(
            NAME ui-translations
            COMMAND ${Python3_EXECUTABLE}
                    ${CMAKE_SOURCE_DIR}/tests/test_ui_translations.py
        )
        add_test(
            NAME help-pages
            COMMAND ${Python3_EXECUTABLE}
                    ${CMAKE_SOURCE_DIR}/tests/test_help_pages.py
        )
        add_test(
            NAME review-page-texts
            COMMAND ${Python3_EXECUTABLE}
                    ${CMAKE_SOURCE_DIR}/tests/test_review_page_texts.py
        )
        add_test(
            NAME semantic-pack-builder
            COMMAND ${Python3_EXECUTABLE}
                    ${CMAKE_SOURCE_DIR}/tests/test_semantic_pack_builder.py
        )
        add_test(
            NAME semantic-worker-protocol
            COMMAND ${Python3_EXECUTABLE}
                    ${CMAKE_SOURCE_DIR}/tests/test_semantic_worker_protocol.py
        )
    endif()
endif()

if(APPLE)
    target_link_libraries(verdad PRIVATE
        "-framework Cocoa"
        "-framework Carbon"
        "-framework ApplicationServices"
        # SWORD static library has external references to these macOS system libraries.
        z bz2 curl
    )
    target_link_libraries(verdad-bench PRIVATE
        "-framework Cocoa"
        "-framework Carbon"
        "-framework ApplicationServices"
        z bz2 curl
    )
elseif(WIN32)
    target_link_libraries(verdad PRIVATE shell32)
    target_link_libraries(verdad-bench PRIVATE shell32)
endif()

configure_file(
    "${CMAKE_SOURCE_DIR}/src/app/BuildConfig.h.in"
    "${CMAKE_BINARY_DIR}/generated/app/BuildConfig.h"
    @ONLY
)

if(UNIX AND NOT APPLE)
    configure_file(
        "${CMAKE_SOURCE_DIR}/data/verdad.desktop.in"
        "${CMAKE_BINARY_DIR}/verdad.desktop"
        @ONLY
    )

    configure_file(
        "${CMAKE_SOURCE_DIR}/data/io.github.mozmck.Verdad.metainfo.xml.in"
        "${CMAKE_BINARY_DIR}/io.github.mozmck.Verdad.metainfo.xml"
        @ONLY
    )
endif()

if(APPLE)
    configure_file(
        "${CMAKE_SOURCE_DIR}/data/Info.plist.in"
        "${CMAKE_BINARY_DIR}/Info.plist"
        @ONLY
    )
endif()

set(VERDAD_BUNDLE_NAME
    "verdad-${PROJECT_VERSION}-${CMAKE_SYSTEM_NAME}-${CMAKE_SYSTEM_PROCESSOR}")
set(VERDAD_BUNDLE_DIR "${CMAKE_BINARY_DIR}/${VERDAD_BUNDLE_NAME}")

set(VERDAD_HAS_SWORD_COMMON_DATA OFF)
if(IS_DIRECTORY "${VERDAD_SWORD_SHARE_DIR}/locales.d" AND
   EXISTS "${VERDAD_SWORD_GLOBALS_CONF}")
    set(VERDAD_HAS_SWORD_COMMON_DATA ON)
elseif(APPLE OR WIN32)
    message(WARNING
        "SWORD common data was not found; app bundle/package targets will "
        "need system SWORD data at runtime.")
endif()

function(verdad_append_copy_sword_common_data out_var destination)
    set(commands)
    if(VERDAD_HAS_SWORD_COMMON_DATA)
        list(APPEND commands
            COMMAND ${CMAKE_COMMAND} -E make_directory "${destination}"
            COMMAND ${CMAKE_COMMAND} -E make_directory "${destination}/mods.d"
            COMMAND ${CMAKE_COMMAND} -E copy_directory
                    "${VERDAD_SWORD_SHARE_DIR}/locales.d"
                    "${destination}/locales.d"
            COMMAND ${CMAKE_COMMAND} -E copy
                    "${VERDAD_SWORD_GLOBALS_CONF}"
                    "${destination}/mods.d/globals.conf")
    endif()
    set(${out_var} ${commands} PARENT_SCOPE)
endfunction()

# The help pages: help.html and translation-guide.html in English, and for each other
# language a version such as help.es.html.
file(GLOB VERDAD_HELP_PAGES CONFIGURE_DEPENDS
    "${CMAKE_SOURCE_DIR}/data/help*.html"
    "${CMAKE_SOURCE_DIR}/data/translation-guide*.html"
)

# Copy runtime CSS asset into the build tree on every build invocation.
add_custom_target(copy_runtime_assets ALL
    COMMAND ${CMAKE_COMMAND} -E make_directory "${CMAKE_BINARY_DIR}/data"
    COMMAND ${CMAKE_COMMAND} -E copy
            "${CMAKE_SOURCE_DIR}/data/master.css"
            "${CMAKE_BINARY_DIR}/data/master.css"
    COMMAND ${CMAKE_COMMAND} -E copy
            ${VERDAD_HELP_PAGES}
            "${CMAKE_BINARY_DIR}/data"
    COMMAND ${CMAKE_COMMAND} -E copy_directory
            "${CMAKE_SOURCE_DIR}/data/lang"
            "${CMAKE_BINARY_DIR}/data/lang"
    COMMAND ${CMAKE_COMMAND} -E copy
            "${CMAKE_SOURCE_DIR}/data/masterRepoList.conf"
            "${CMAKE_BINARY_DIR}/data/masterRepoList.conf"
    COMMAND ${CMAKE_COMMAND} -E copy
            "${CMAKE_SOURCE_DIR}/data/verdad_icon.png"
            "${CMAKE_BINARY_DIR}/data/verdad_icon.png"
    COMMAND ${CMAKE_COMMAND} -E copy
            "${CMAKE_SOURCE_DIR}/data/verdad_icon_128.png"
            "${CMAKE_BINARY_DIR}/data/verdad_icon_128.png"
    COMMAND ${CMAKE_COMMAND} -E copy
            "${CMAKE_SOURCE_DIR}/data/verdad_icon_24.png"
            "${CMAKE_BINARY_DIR}/data/verdad_icon_24.png"
    VERBATIM
)
add_dependencies(verdad copy_runtime_assets)

# Installation
if(WIN32)
    install(TARGETS verdad
        RUNTIME DESTINATION .)
    install(FILES
        LICENSE
        DESTINATION .)
    install(FILES
        data/master.css
        ${VERDAD_HELP_PAGES}
        data/masterRepoList.conf
        data/verdad_icon.png
        data/verdad_icon_128.png
        data/verdad_icon_24.png
        DESTINATION data)
    install(DIRECTORY data/lang
        DESTINATION data)
    install(DIRECTORY LICENSES
        DESTINATION .)
    if(VERDAD_HAS_SWORD_COMMON_DATA)
        install(DIRECTORY "${VERDAD_SWORD_SHARE_DIR}/locales.d"
            DESTINATION sword)
        install(FILES "${VERDAD_SWORD_GLOBALS_CONF}"
            DESTINATION sword/mods.d
            RENAME globals.conf)
    endif()
else()
    install(TARGETS verdad DESTINATION ${CMAKE_INSTALL_BINDIR})
    install(FILES
        LICENSE
        data/master.css
        ${VERDAD_HELP_PAGES}
        data/masterRepoList.conf
        data/verdad_icon.png
        data/verdad_icon_128.png
        data/verdad_icon_24.png
        DESTINATION ${CMAKE_INSTALL_DATADIR}/verdad)
    install(DIRECTORY data/lang LICENSES
        DESTINATION ${CMAKE_INSTALL_DATADIR}/verdad)
    if(APPLE AND VERDAD_HAS_SWORD_COMMON_DATA)
        install(DIRECTORY "${VERDAD_SWORD_SHARE_DIR}/locales.d"
            DESTINATION ${CMAKE_INSTALL_DATADIR}/sword)
        install(FILES "${VERDAD_SWORD_GLOBALS_CONF}"
            DESTINATION ${CMAKE_INSTALL_DATADIR}/sword/mods.d
            RENAME globals.conf)
    endif()
    if(UNIX AND NOT APPLE)
        install(SCRIPT "${CMAKE_BINARY_DIR}/InstallBundledRuntime.cmake")
    endif()
endif()

if(UNIX AND NOT APPLE)
    install(FILES "${CMAKE_BINARY_DIR}/verdad.desktop"
        DESTINATION ${CMAKE_INSTALL_DATADIR}/applications)
    install(FILES "${CMAKE_BINARY_DIR}/io.github.mozmck.Verdad.metainfo.xml"
        DESTINATION ${CMAKE_INSTALL_DATADIR}/metainfo)
    install(FILES data/verdad_icon_128.png
        DESTINATION ${CMAKE_INSTALL_DATADIR}/pixmaps
        RENAME verdad.png)
    install(FILES data/verdad_icon_128.png
        DESTINATION ${CMAKE_INSTALL_DATADIR}/icons/hicolor/128x128/apps
        RENAME verdad.png)
    install(FILES data/verdad_icon_24.png
        DESTINATION ${CMAKE_INSTALL_DATADIR}/icons/hicolor/24x24/apps
        RENAME verdad.png)
endif()

# ============================================================================
# Linux packaging targets (bundle, deb, AppImage)
# ============================================================================
if(UNIX AND NOT APPLE)
    set(VERDAD_BUNDLE_ARCHIVE "${CMAKE_BINARY_DIR}/${VERDAD_BUNDLE_NAME}.tar.gz")

    add_custom_command(
        OUTPUT "${VERDAD_BUNDLE_ARCHIVE}"
        COMMAND ${CMAKE_COMMAND} -E rm -rf "${VERDAD_BUNDLE_DIR}"
        COMMAND ${CMAKE_COMMAND} -E rm -f "${VERDAD_BUNDLE_ARCHIVE}"
        COMMAND ${CMAKE_COMMAND} -E env
                DESTDIR=${VERDAD_BUNDLE_DIR}
                ${CMAKE_COMMAND}
                -DCMAKE_INSTALL_PREFIX=/
                -DCMAKE_INSTALL_CONFIG_NAME=$<CONFIG>
                -DCMAKE_INSTALL_LOCAL_ONLY=1
                -P ${CMAKE_BINARY_DIR}/cmake_install.cmake
        COMMAND ${CMAKE_COMMAND} -E copy "${CMAKE_SOURCE_DIR}/install.sh"
                "${VERDAD_BUNDLE_DIR}/install.sh"
        COMMAND /bin/chmod 0755 "${VERDAD_BUNDLE_DIR}/install.sh"
        COMMAND ${CMAKE_COMMAND} -E chdir "${CMAKE_BINARY_DIR}"
                ${CMAKE_COMMAND} -E tar "cfvz" "${VERDAD_BUNDLE_ARCHIVE}"
                "${VERDAD_BUNDLE_NAME}"
        DEPENDS
            verdad
            copy_runtime_assets
            "${VERDAD_SWORD_GLOBALS_CONF}"
            "${CMAKE_SOURCE_DIR}/install.sh"
            "${CMAKE_BINARY_DIR}/InstallBundledRuntime.cmake"
        VERBATIM
    )

    add_custom_target(bundle
        DEPENDS "${VERDAD_BUNDLE_ARCHIVE}"
    )
    find_program(VERDAD_DPKG_EXECUTABLE NAMES dpkg)
    find_program(VERDAD_DPKG_DEB_EXECUTABLE NAMES dpkg-deb)
    find_program(VERDAD_DPKG_SHLIBDEPS_EXECUTABLE NAMES dpkg-shlibdeps)

    if(VERDAD_DPKG_EXECUTABLE AND VERDAD_DPKG_DEB_EXECUTABLE
       AND VERDAD_DPKG_SHLIBDEPS_EXECUTABLE)
        execute_process(
            COMMAND ${VERDAD_DPKG_EXECUTABLE} --print-architecture
            OUTPUT_VARIABLE VERDAD_DEB_ARCH
            OUTPUT_STRIP_TRAILING_WHITESPACE
        )

        if(NOT VERDAD_DEB_ARCH)
            if(CMAKE_SYSTEM_PROCESSOR MATCHES "^(x86_64|amd64)$")
                set(VERDAD_DEB_ARCH "amd64")
            else()
                set(VERDAD_DEB_ARCH "${CMAKE_SYSTEM_PROCESSOR}")
            endif()
        endif()

        set(VERDAD_DEB_WORK_DIR "${CMAKE_BINARY_DIR}/deb")
        set(VERDAD_DEB_PACKAGE_ROOT "${VERDAD_DEB_WORK_DIR}/pkgroot")
        set(VERDAD_DEB_OUTPUT
            "${CMAKE_BINARY_DIR}/verdad_${PROJECT_VERSION}_${VERDAD_DEB_ARCH}.deb")

        add_custom_target(deb
            COMMAND ${CMAKE_COMMAND} -E rm -rf ${VERDAD_DEB_WORK_DIR}
            COMMAND ${CMAKE_COMMAND} -E make_directory ${VERDAD_DEB_WORK_DIR}
            COMMAND ${CMAKE_COMMAND} -E env
                    DESTDIR=${VERDAD_DEB_PACKAGE_ROOT}
                    ${CMAKE_COMMAND}
                    -DCMAKE_INSTALL_PREFIX=/usr
                    -DCMAKE_INSTALL_CONFIG_NAME=$<CONFIG>
                    -DCMAKE_INSTALL_LOCAL_ONLY=1
                    -P ${CMAKE_BINARY_DIR}/cmake_install.cmake
            COMMAND ${CMAKE_COMMAND} -E rename
                    ${VERDAD_DEB_PACKAGE_ROOT}/usr/share/sword
                    ${VERDAD_DEB_PACKAGE_ROOT}/usr/share/verdad/sword
            COMMAND ${CMAKE_COMMAND}
                    -DWORK_DIR=${VERDAD_DEB_WORK_DIR}
                    -DPACKAGE_ROOT=${VERDAD_DEB_PACKAGE_ROOT}
                    -DOUTPUT_FILE=${VERDAD_DEB_OUTPUT}
                    -DPACKAGE_NAME=verdad
                    -DPACKAGE_VERSION=${PROJECT_VERSION}
                    -DPACKAGE_ARCH=${VERDAD_DEB_ARCH}
                    -DPACKAGE_SECTION=education
                    -DPACKAGE_PRIORITY=optional
                    -DPACKAGE_MAINTAINER=Verdad\ maintainers
                    -DPACKAGE_SUMMARY=Desktop\ Bible\ study\ application\ for\ CrossWire\ SWORD\ modules
                    -DPACKAGE_DESCRIPTION=Verdad\ is\ a\ desktop\ Bible\ study\ application\ for\ CrossWire\ SWORD\ modules.
                    -DPRIVATE_LIBDIR=${CMAKE_INSTALL_LIBDIR}
                    -DDPKG_DEB_EXECUTABLE=${VERDAD_DPKG_DEB_EXECUTABLE}
                    -DDPKG_SHLIBDEPS_EXECUTABLE=${VERDAD_DPKG_SHLIBDEPS_EXECUTABLE}
                    -P ${CMAKE_SOURCE_DIR}/cmake/BuildDebPackage.cmake
            DEPENDS verdad copy_runtime_assets
            USES_TERMINAL
            VERBATIM
        )
    else()
        message(STATUS
            "Debian packaging target disabled; dpkg, dpkg-deb, or dpkg-shlibdeps not found.")
    endif()
endif()

if(UNIX AND NOT APPLE)
    if(CMAKE_SYSTEM_PROCESSOR MATCHES "^(x86_64|amd64)$")
        set(VERDAD_APPIMAGE_ARCH "x86_64")
    else()
        set(VERDAD_APPIMAGE_ARCH "${CMAKE_SYSTEM_PROCESSOR}")
    endif()

    set(VERDAD_APPIMAGE_TOOLS_DIR "${CMAKE_SOURCE_DIR}/tools/appimage-tools")
    set(VERDAD_LINUXDEPLOY_APPIMAGE
        "${VERDAD_APPIMAGE_TOOLS_DIR}/linuxdeploy-${VERDAD_APPIMAGE_ARCH}.AppImage")
    set(VERDAD_LINUXDEPLOY_PLUGIN_APPIMAGE
        "${VERDAD_APPIMAGE_TOOLS_DIR}/linuxdeploy-plugin-appimage-${VERDAD_APPIMAGE_ARCH}.AppImage")
    set(VERDAD_LINUXDEPLOY_URL
        "https://github.com/linuxdeploy/linuxdeploy/releases/latest/download/linuxdeploy-${VERDAD_APPIMAGE_ARCH}.AppImage"
        CACHE STRING "Download URL for linuxdeploy")
    set(VERDAD_LINUXDEPLOY_PLUGIN_APPIMAGE_URL
        "https://github.com/linuxdeploy/linuxdeploy-plugin-appimage/releases/latest/download/linuxdeploy-plugin-appimage-${VERDAD_APPIMAGE_ARCH}.AppImage"
        CACHE STRING "Download URL for the linuxdeploy AppImage plugin")

    set(VERDAD_APPIMAGE_WORK_DIR "${CMAKE_BINARY_DIR}/appimage")
    set(VERDAD_APPIMAGE_APPDIR "${VERDAD_APPIMAGE_WORK_DIR}/AppDir")
    set(VERDAD_APPIMAGE_OUTPUT
        "${CMAKE_BINARY_DIR}/verdad-${PROJECT_VERSION}-${CMAKE_SYSTEM_NAME}-${VERDAD_APPIMAGE_ARCH}.AppImage")

    add_custom_target(appimage
        COMMAND ${CMAKE_COMMAND}
                -DVERDAD_APPIMAGE_TOOLS_DIR=${VERDAD_APPIMAGE_TOOLS_DIR}
                -DVERDAD_LINUXDEPLOY_URL=${VERDAD_LINUXDEPLOY_URL}
                -DVERDAD_LINUXDEPLOY_APPIMAGE=${VERDAD_LINUXDEPLOY_APPIMAGE}
                -DVERDAD_LINUXDEPLOY_PLUGIN_APPIMAGE_URL=${VERDAD_LINUXDEPLOY_PLUGIN_APPIMAGE_URL}
                -DVERDAD_LINUXDEPLOY_PLUGIN_APPIMAGE=${VERDAD_LINUXDEPLOY_PLUGIN_APPIMAGE}
                -P ${CMAKE_SOURCE_DIR}/cmake/DownloadAppImageTools.cmake
        COMMAND ${CMAKE_COMMAND} -E rm -rf ${VERDAD_APPIMAGE_WORK_DIR}
        COMMAND ${CMAKE_COMMAND} -E make_directory ${VERDAD_APPIMAGE_WORK_DIR}
        COMMAND ${CMAKE_COMMAND} -E env
                DESTDIR=${VERDAD_APPIMAGE_APPDIR}
                VERDAD_SKIP_BUNDLED_RUNTIME_INSTALL=1
                ${CMAKE_COMMAND}
                -DCMAKE_INSTALL_PREFIX=/usr
                -DCMAKE_INSTALL_CONFIG_NAME=$<CONFIG>
                -DCMAKE_INSTALL_LOCAL_ONLY=1
                -P ${CMAKE_BINARY_DIR}/cmake_install.cmake
        COMMAND ${CMAKE_COMMAND}
                -DAPPDIR=${VERDAD_APPIMAGE_APPDIR}
                -DSWORD_SHARE_DIR=${VERDAD_SWORD_SHARE_DIR}
                -DSWORD_GLOBALS_CONF=${VERDAD_SWORD_GLOBALS_CONF}
                -P ${CMAKE_SOURCE_DIR}/cmake/PrepareAppImage.cmake
        COMMAND ${CMAKE_COMMAND} -E chdir ${VERDAD_APPIMAGE_WORK_DIR}
                ${CMAKE_COMMAND} -E env
                APPIMAGE_EXTRACT_AND_RUN=1
                ARCH=${VERDAD_APPIMAGE_ARCH}
                ${VERDAD_LINUXDEPLOY_APPIMAGE}
                --appdir ${VERDAD_APPIMAGE_APPDIR}
                --desktop-file ${VERDAD_APPIMAGE_APPDIR}/usr/share/applications/verdad.desktop
                --icon-file ${VERDAD_APPIMAGE_APPDIR}/usr/share/icons/hicolor/128x128/apps/verdad.png
                --executable ${VERDAD_APPIMAGE_APPDIR}/usr/bin/verdad
                --output appimage
        COMMAND ${CMAKE_COMMAND}
                -DWORK_DIR=${VERDAD_APPIMAGE_WORK_DIR}
                -DOUTPUT_FILE=${VERDAD_APPIMAGE_OUTPUT}
                -P ${CMAKE_SOURCE_DIR}/cmake/RenameAppImage.cmake
        DEPENDS verdad copy_runtime_assets
        USES_TERMINAL
        VERBATIM
    )
endif()

# ============================================================================
# macOS packaging target (app bundle)
# ============================================================================
if(APPLE)
    set(VERDAD_APP_BUNDLE "${CMAKE_BINARY_DIR}/Verdad.app")
    set(VERDAD_APP_CONTENTS "${VERDAD_APP_BUNDLE}/Contents")
    set(VERDAD_APP_RESOURCES "${VERDAD_APP_CONTENTS}/Resources")
    set(VERDAD_APP_MACOS "${VERDAD_APP_CONTENTS}/MacOS")
    verdad_append_copy_sword_common_data(
        VERDAD_MAC_SWORD_COMMON_DATA_COMMANDS
        "${VERDAD_APP_RESOURCES}/sword")

    add_custom_target(app
        COMMAND ${CMAKE_COMMAND} -E rm -rf "${VERDAD_APP_BUNDLE}"
        COMMAND ${CMAKE_COMMAND} -E make_directory "${VERDAD_APP_MACOS}"
        COMMAND ${CMAKE_COMMAND} -E make_directory "${VERDAD_APP_RESOURCES}"
        COMMAND ${CMAKE_COMMAND} -E copy "$<TARGET_FILE:verdad>"
                "${VERDAD_APP_MACOS}/verdad"
        COMMAND ${CMAKE_COMMAND} -E copy "${CMAKE_BINARY_DIR}/Info.plist"
                "${VERDAD_APP_CONTENTS}/Info.plist"
        COMMAND ${CMAKE_COMMAND} -E copy "${CMAKE_SOURCE_DIR}/data/verdad.icns"
                "${VERDAD_APP_RESOURCES}/verdad.icns"
        COMMAND ${CMAKE_COMMAND} -E copy "${CMAKE_SOURCE_DIR}/data/master.css"
                "${VERDAD_APP_RESOURCES}/master.css"
        COMMAND ${CMAKE_COMMAND} -E copy ${VERDAD_HELP_PAGES}
                "${VERDAD_APP_RESOURCES}"
        COMMAND ${CMAKE_COMMAND} -E copy_directory "${CMAKE_SOURCE_DIR}/data/lang"
                "${VERDAD_APP_RESOURCES}/lang"
        COMMAND ${CMAKE_COMMAND} -E copy "${CMAKE_SOURCE_DIR}/data/masterRepoList.conf"
                "${VERDAD_APP_RESOURCES}/masterRepoList.conf"
        COMMAND ${CMAKE_COMMAND} -E copy "${CMAKE_SOURCE_DIR}/data/verdad_icon.png"
                "${VERDAD_APP_RESOURCES}/verdad_icon.png"
        COMMAND ${CMAKE_COMMAND} -E copy "${CMAKE_SOURCE_DIR}/data/verdad_icon_128.png"
                "${VERDAD_APP_RESOURCES}/verdad_icon_128.png"
        COMMAND ${CMAKE_COMMAND} -E copy "${CMAKE_SOURCE_DIR}/data/verdad_icon_24.png"
                "${VERDAD_APP_RESOURCES}/verdad_icon_24.png"
        COMMAND ${CMAKE_COMMAND} -E copy "${CMAKE_SOURCE_DIR}/LICENSE"
                "${VERDAD_APP_RESOURCES}/LICENSE"
        COMMAND ${CMAKE_COMMAND} -E copy_directory "${CMAKE_SOURCE_DIR}/LICENSES"
                "${VERDAD_APP_RESOURCES}/LICENSES"
        ${VERDAD_MAC_SWORD_COMMON_DATA_COMMANDS}
        # Ad-hoc sign the finished bundle so its resources are sealed. The
        # linker only signs the bare executable on Apple silicon, which makes
        # downloaded copies of the bundle show up as "damaged".
        COMMAND codesign --force --sign - "${VERDAD_APP_BUNDLE}"
        COMMAND codesign --verify --strict "${VERDAD_APP_BUNDLE}"
        DEPENDS verdad copy_runtime_assets
        COMMENT "Assembling Verdad.app bundle"
        VERBATIM
    )

    set(VERDAD_DMG_OUTPUT "${CMAKE_BINARY_DIR}/${VERDAD_BUNDLE_NAME}.dmg")
    set(VERDAD_DMG_STAGING "${CMAKE_BINARY_DIR}/dmg-staging")
    add_custom_target(dmg
        COMMAND ${CMAKE_COMMAND} -E rm -f "${VERDAD_DMG_OUTPUT}"
        COMMAND ${CMAKE_COMMAND} -E rm -rf "${VERDAD_DMG_STAGING}"
        COMMAND ${CMAKE_COMMAND} -E make_directory "${VERDAD_DMG_STAGING}"
        COMMAND ditto "${VERDAD_APP_BUNDLE}" "${VERDAD_DMG_STAGING}/Verdad.app"
        COMMAND ${CMAKE_COMMAND} -E create_symlink /Applications
                "${VERDAD_DMG_STAGING}/Applications"
        COMMAND hdiutil create -volname "Verdad"
                -srcfolder "${VERDAD_DMG_STAGING}"
                -ov -format UDZO
                "${VERDAD_DMG_OUTPUT}"
        DEPENDS app
        COMMENT "Creating ${VERDAD_BUNDLE_NAME}.dmg"
        VERBATIM
    )
endif()

# ============================================================================
# Windows packaging target (zip)
# ============================================================================
if(WIN32)
    set(VERDAD_WIN_DIR "${VERDAD_BUNDLE_DIR}")
    set(VERDAD_WIN_ZIP "${CMAKE_BINARY_DIR}/${VERDAD_BUNDLE_NAME}.zip")
    set(VERDAD_WIN_MSI "${CMAKE_BINARY_DIR}/${VERDAD_BUNDLE_NAME}.msi")
    set(VERDAD_WIN_LICENSE_TXT "${CMAKE_BINARY_DIR}/LICENSE.txt")
    verdad_append_copy_sword_common_data(
        VERDAD_WIN_SWORD_COMMON_DATA_COMMANDS
        "${VERDAD_WIN_DIR}/sword")

    configure_file(
        "${CMAKE_SOURCE_DIR}/LICENSE"
        "${VERDAD_WIN_LICENSE_TXT}"
        COPYONLY
    )

    add_custom_target(winzip
        COMMAND ${CMAKE_COMMAND} -E rm -rf "${VERDAD_WIN_DIR}"
        COMMAND ${CMAKE_COMMAND} -E make_directory "${VERDAD_WIN_DIR}/data"
        COMMAND ${CMAKE_COMMAND} -E copy "$<TARGET_FILE:verdad>"
                "${VERDAD_WIN_DIR}/verdad.exe"
        COMMAND ${CMAKE_COMMAND} -E copy "${CMAKE_SOURCE_DIR}/data/master.css"
                "${VERDAD_WIN_DIR}/data/master.css"
        COMMAND ${CMAKE_COMMAND} -E copy ${VERDAD_HELP_PAGES}
                "${VERDAD_WIN_DIR}/data"
        COMMAND ${CMAKE_COMMAND} -E copy_directory "${CMAKE_SOURCE_DIR}/data/lang"
                "${VERDAD_WIN_DIR}/data/lang"
        COMMAND ${CMAKE_COMMAND} -E copy "${CMAKE_SOURCE_DIR}/data/masterRepoList.conf"
                "${VERDAD_WIN_DIR}/data/masterRepoList.conf"
        COMMAND ${CMAKE_COMMAND} -E copy "${CMAKE_SOURCE_DIR}/data/verdad_icon.png"
                "${VERDAD_WIN_DIR}/data/verdad_icon.png"
        COMMAND ${CMAKE_COMMAND} -E copy "${CMAKE_SOURCE_DIR}/data/verdad_icon_128.png"
                "${VERDAD_WIN_DIR}/data/verdad_icon_128.png"
        COMMAND ${CMAKE_COMMAND} -E copy "${CMAKE_SOURCE_DIR}/data/verdad_icon_24.png"
                "${VERDAD_WIN_DIR}/data/verdad_icon_24.png"
        COMMAND ${CMAKE_COMMAND} -E copy "${CMAKE_SOURCE_DIR}/LICENSE"
                "${VERDAD_WIN_DIR}/LICENSE"
        COMMAND ${CMAKE_COMMAND} -E copy_directory "${CMAKE_SOURCE_DIR}/LICENSES"
                "${VERDAD_WIN_DIR}/LICENSES"
        ${VERDAD_WIN_SWORD_COMMON_DATA_COMMANDS}
        COMMAND ${CMAKE_COMMAND} -E chdir "${CMAKE_BINARY_DIR}"
                ${CMAKE_COMMAND} -E tar "cf" "${VERDAD_WIN_ZIP}" --format=zip
                "${VERDAD_BUNDLE_NAME}"
        DEPENDS verdad copy_runtime_assets
        COMMENT "Creating ${VERDAD_BUNDLE_NAME}.zip"
        VERBATIM
    )

    set(CPACK_PACKAGE_NAME "Verdad")
    set(CPACK_PACKAGE_VENDOR "Verdad maintainers")
    set(CPACK_PACKAGE_DESCRIPTION_SUMMARY
        "Desktop Bible study application for CrossWire SWORD modules")
    set(CPACK_PACKAGE_INSTALL_DIRECTORY "Verdad")
    set(CPACK_PACKAGE_FILE_NAME "${VERDAD_BUNDLE_NAME}")
    set(CPACK_PACKAGE_EXECUTABLES "verdad;Verdad")
    set(CPACK_RESOURCE_FILE_LICENSE "${VERDAD_WIN_LICENSE_TXT}")
    set(CPACK_WIX_UPGRADE_GUID "985E9F89-FBF0-4450-A40E-30D2D9920B97")
    set(CPACK_WIX_PROGRAM_MENU_FOLDER "Verdad")
    set(CPACK_WIX_VERSION 3)
    include(CPack)

    add_custom_target(msi
        COMMAND ${CMAKE_COMMAND} -E rm -f "${VERDAD_WIN_MSI}"
        COMMAND ${CMAKE_CPACK_COMMAND} -G WIX -C $<CONFIG>
                --config "${CMAKE_BINARY_DIR}/CPackConfig.cmake"
        DEPENDS verdad copy_runtime_assets
        COMMENT "Creating ${VERDAD_BUNDLE_NAME}.msi"
        VERBATIM
    )
endif()

# ============================================================================
# SWORD (vendored, static)
# ============================================================================
# Keep this block last: cmake/SwordBuild swallows SWORD's install rules, and
# install() commands are only recorded before that override takes effect.
set(LIBSWORD_LIBRARY_TYPE Static CACHE STRING "SWORD library type" FORCE)
set(SWORD_BUILD_UTILS No CACHE STRING "Build SWORD utilities" FORCE)
set(SWORD_BUILD_EXAMPLES No CACHE STRING "Build SWORD examples" FORCE)
set(SWORD_BUILD_TESTS OFF CACHE BOOL "Build SWORD tests" FORCE)
set(SWORD_NO_CLUCENE Yes CACHE STRING "Disable SWORD CLucene support" FORCE)
set(SWORD_NO_XZ Yes CACHE STRING "Disable SWORD XZ support" FORCE)
add_subdirectory(cmake/SwordBuild)
