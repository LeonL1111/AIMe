set(AIME_SETTINGS_SOURCES
    services/ErrorPresenter.cpp
    services/ErrorPresenter.hpp
    services/BenchmarkResultReader.cpp
    services/BenchmarkResultReader.hpp
    services/HotkeyCodec.cpp
    services/HotkeyCodec.hpp
    services/AnalysisPackageReader.cpp
    services/AnalysisPackageReader.hpp
    services/ConfigurationService.cpp
    services/ConfigurationService.hpp
    services/DataMigration.cpp
    services/DataMigration.hpp
    services/StoreFiles.cpp
    services/StoreFiles.hpp
    services/ProfileService.cpp
    services/ProfileService.hpp
    services/SettingsStore.cpp
    services/SettingsStore.hpp)
file(SHA256 "${PROJECT_SOURCE_DIR}/contracts/DesktopSettings.schema.json" AIME_SETTINGS_DEFINITION_SHA256)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${PROJECT_SOURCE_DIR}/contracts/DesktopSettings.schema.json")
add_compile_definitions("AIME_SETTINGS_DEFINITION_SHA256=\"${AIME_SETTINGS_DEFINITION_SHA256}\"")

set(AIME_DESKTOP_UI_SOURCES
    ${AIME_SETTINGS_SOURCES}
    services/DiagnosticService.cpp
    services/DiagnosticService.hpp
    services/BenchmarkCoordinator.cpp
    services/BenchmarkCoordinator.hpp
    ui/BenchmarkPage.cpp
    ui/BenchmarkPage.hpp
    models/BenchmarkMetricModel.cpp
    models/BenchmarkMetricModel.hpp
    ui/BenchmarkResultsView.cpp
    ui/BenchmarkResultsView.hpp
    models/LogModel.cpp
    models/LogModel.hpp
    services/LogService.cpp
    services/LogService.hpp
    services/ProfileCoordinator.cpp
    services/ProfileCoordinator.hpp
    app/AppController.cpp
    app/AppController.hpp
    app/MainWindow.cpp
    app/MainWindow.hpp
    ui/Pages.cpp
    ui/Pages.hpp
    ui/HotkeyEditor.cpp
    ui/HotkeyEditor.hpp
    ui/Theme.cpp
    ui/Theme.hpp
    services/PathService.cpp
    services/PathService.hpp
    services/WindowsChildProcess.cpp
    services/WindowsChildProcess.hpp
    services/CoreSupervisor.cpp
    services/CoreSupervisor.hpp
    services/ControlClient.cpp
    services/ControlClient.hpp
    services/PreviewOptions.hpp
    models/RuntimeStateModel.cpp
    models/RuntimeStateModel.hpp
    models/ParameterEditModel.cpp
    models/ParameterEditModel.hpp
    models/ParameterTableModel.cpp
    models/ParameterTableModel.hpp
    ui/ParameterValueDelegate.cpp
    ui/ParameterValueDelegate.hpp)

function(aime_desktop_resources target)
    qt_add_resources(${target} "${target}_resources"
        PREFIX "/aime"
        FILES resources/theme.qss resources/tracking-parameters.zh-CN.json)
endfunction()

qt_add_executable(AIMeDesktop MANUAL_FINALIZATION WIN32 app/main.cpp ${AIME_DESKTOP_UI_SOURCES})
target_link_libraries(AIMeDesktop PRIVATE Qt6::Core Qt6::Gui Qt6::Widgets Qt6::Network
    aime_config aime_runtime MINIZIP::minizip spdlog::spdlog)
target_include_directories(AIMeDesktop PRIVATE "${AIME_NLOHMANN_JSON_INCLUDE_DIR}")
set_target_properties(AIMeDesktop PROPERTIES OUTPUT_NAME AIMe
    AUTORCC ON RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin/desktop")
aime_compile_options(AIMeDesktop)
aime_desktop_resources(AIMeDesktop)
aime_pe_resources(AIMeDesktop desktop)
aime_component_metadata(AIMeDesktop desktop)
qt_finalize_executable(AIMeDesktop)
if(DEFINED AIME_CANDIDATE_ID)
    install(TARGETS AIMeDesktop
        RUNTIME DESTINATION .
        COMPONENT Runtime)
endif()

if(BUILD_TESTING)
    find_package(Qt6 6.11.3 EXACT REQUIRED COMPONENTS Test)
    qt_add_executable(DiagnosticServiceTests MANUAL_FINALIZATION
        "${PROJECT_SOURCE_DIR}/tests/desktop/DiagnosticServiceTests.cpp"
        models/LogModel.cpp models/LogModel.hpp
        services/ErrorPresenter.cpp services/ErrorPresenter.hpp
        services/DiagnosticService.cpp services/DiagnosticService.hpp
        services/StoreFiles.cpp services/StoreFiles.hpp)
    target_link_libraries(DiagnosticServiceTests PRIVATE Qt6::Gui Qt6::Test aime_runtime)
    target_include_directories(DiagnosticServiceTests PRIVATE services "${AIME_NLOHMANN_JSON_INCLUDE_DIR}")
    set_target_properties(DiagnosticServiceTests PROPERTIES WIN32_EXECUTABLE FALSE
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tests")
    aime_compile_options(DiagnosticServiceTests)
    qt_finalize_executable(DiagnosticServiceTests)
    add_test(NAME DiagnosticServiceTests COMMAND DiagnosticServiceTests -o -,txt)
    qt_add_executable(BenchmarkResultReaderTests MANUAL_FINALIZATION
        "${PROJECT_SOURCE_DIR}/tests/desktop/BenchmarkResultReaderTests.cpp"
        services/BenchmarkResultReader.cpp services/BenchmarkResultReader.hpp)
    target_link_libraries(BenchmarkResultReaderTests PRIVATE Qt6::Core Qt6::Test aime_runtime)
    target_include_directories(BenchmarkResultReaderTests PRIVATE "${AIME_NLOHMANN_JSON_INCLUDE_DIR}")
    target_compile_definitions(BenchmarkResultReaderTests PRIVATE
        "AIME_BENCHMARK_FIXTURES=\"${PROJECT_SOURCE_DIR}/benchmark\"")
    set_target_properties(BenchmarkResultReaderTests PROPERTIES WIN32_EXECUTABLE FALSE
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tests")
    aime_compile_options(BenchmarkResultReaderTests)
    qt_finalize_executable(BenchmarkResultReaderTests)
    add_test(NAME BenchmarkResultReaderTests COMMAND BenchmarkResultReaderTests -o -,txt)
    qt_add_executable(BenchmarkResultsViewTests MANUAL_FINALIZATION
        "${PROJECT_SOURCE_DIR}/tests/desktop/BenchmarkResultsViewTests.cpp"
        ${AIME_SETTINGS_SOURCES} models/BenchmarkMetricModel.cpp models/BenchmarkMetricModel.hpp
        ui/BenchmarkResultsView.cpp ui/BenchmarkResultsView.hpp)
    target_link_libraries(BenchmarkResultsViewTests PRIVATE Qt6::Widgets Qt6::Test aime_runtime aime_config MINIZIP::minizip)
    target_include_directories(BenchmarkResultsViewTests PRIVATE "${AIME_NLOHMANN_JSON_INCLUDE_DIR}")
    target_compile_definitions(BenchmarkResultsViewTests PRIVATE
        "AIME_ARCHIVE_FIXTURES=\"${CMAKE_BINARY_DIR}/archive-fixtures\"")
    set_target_properties(BenchmarkResultsViewTests PROPERTIES WIN32_EXECUTABLE FALSE
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tests")
    aime_compile_options(BenchmarkResultsViewTests)
    qt_finalize_executable(BenchmarkResultsViewTests)
    add_test(NAME BenchmarkResultsViewTests COMMAND BenchmarkResultsViewTests -o "${CMAKE_BINARY_DIR}/tests/BenchmarkResultsViewTests.txt,txt")
    set_tests_properties(BenchmarkResultsViewTests PROPERTIES FIXTURES_REQUIRED AnalysisPackageFixtures)
    qt_add_executable(LogServiceTests MANUAL_FINALIZATION
        "${PROJECT_SOURCE_DIR}/tests/desktop/LogServiceTests.cpp"
        services/LogService.cpp services/LogService.hpp models/LogModel.cpp models/LogModel.hpp
        services/ErrorPresenter.cpp services/ErrorPresenter.hpp)
    target_link_libraries(LogServiceTests PRIVATE Qt6::Widgets Qt6::Test aime_runtime)
    target_include_directories(LogServiceTests PRIVATE "${AIME_NLOHMANN_JSON_INCLUDE_DIR}")
    target_compile_definitions(LogServiceTests PRIVATE "AIME_LOG_GUI_FIXTURES=\"${CMAKE_BINARY_DIR}/log-gui-fixtures\"")
    set_target_properties(LogServiceTests PROPERTIES WIN32_EXECUTABLE FALSE
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tests")
    aime_compile_options(LogServiceTests)
    qt_finalize_executable(LogServiceTests)
    add_test(NAME LogServiceTests COMMAND LogServiceTests -platform offscreen -o -,txt
        -o "${CMAKE_BINARY_DIR}/tests/LogServiceTests-results.xml,xunitxml")
    qt_add_executable(HotkeyEditorTests MANUAL_FINALIZATION
        "${PROJECT_SOURCE_DIR}/tests/desktop/HotkeyEditorTests.cpp"
        services/HotkeyCodec.cpp services/HotkeyCodec.hpp ui/HotkeyEditor.cpp ui/HotkeyEditor.hpp)
    target_link_libraries(HotkeyEditorTests PRIVATE Qt6::Widgets Qt6::Test)
    target_compile_definitions(HotkeyEditorTests PRIVATE
        "AIME_HOTKEY_BASELINE=\"${AIME_PROJECT_ROOT}/docs/baseline/fixtures/ui_vectors.json\"")
    set_target_properties(HotkeyEditorTests PROPERTIES WIN32_EXECUTABLE FALSE
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tests")
    aime_compile_options(HotkeyEditorTests)
    qt_finalize_executable(HotkeyEditorTests)
    add_test(NAME HotkeyEditorTests COMMAND HotkeyEditorTests -o -,txt
        -o "${CMAKE_BINARY_DIR}/tests/HotkeyEditorTests-results.xml,xunitxml")
    add_test(NAME AnalysisPackageFixtures COMMAND
        "${AIME_PROJECT_ROOT}/shared/runtime/r2/python/python.exe" -I -B -X utf8
        "${PROJECT_SOURCE_DIR}/tests/AnalysisPackageFixtures.py"
        --native-reader-fixtures "${CMAKE_BINARY_DIR}/archive-fixtures"
        --baseline "${PROJECT_SOURCE_DIR}/defaults/profile.template.json")
    set_tests_properties(AnalysisPackageFixtures PROPERTIES FIXTURES_SETUP AnalysisPackageFixtures)
    add_test(NAME BenchmarkHistoryFixtures COMMAND
        "${AIME_PROJECT_ROOT}/shared/runtime/r2/python/python.exe" -I -B -X utf8
        "${PROJECT_SOURCE_DIR}/tests/BenchmarkHistoryTests.py"
        --native-reader-fixtures "${CMAKE_BINARY_DIR}/history-fixtures")
    set_tests_properties(BenchmarkHistoryFixtures PROPERTIES FIXTURES_SETUP BenchmarkHistoryFixtures TIMEOUT 60)
    qt_add_executable(AnalysisPackageReaderTests MANUAL_FINALIZATION
        "${PROJECT_SOURCE_DIR}/tests/desktop/AnalysisPackageReaderTests.cpp" ${AIME_SETTINGS_SOURCES})
    target_link_libraries(AnalysisPackageReaderTests PRIVATE Qt6::Core Qt6::Test aime_runtime aime_config MINIZIP::minizip)
    target_include_directories(AnalysisPackageReaderTests PRIVATE services "${AIME_NLOHMANN_JSON_INCLUDE_DIR}")
    target_compile_definitions(AnalysisPackageReaderTests PRIVATE
        "AIME_ARCHIVE_FIXTURES=\"${CMAKE_BINARY_DIR}/archive-fixtures\""
        "AIME_HISTORY_FIXTURES=\"${CMAKE_BINARY_DIR}/history-fixtures\"")
    set_target_properties(AnalysisPackageReaderTests PROPERTIES WIN32_EXECUTABLE FALSE
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tests")
    aime_compile_options(AnalysisPackageReaderTests)
    qt_finalize_executable(AnalysisPackageReaderTests)
    add_test(NAME AnalysisPackageReaderTests COMMAND AnalysisPackageReaderTests -o -,txt)
    set_tests_properties(AnalysisPackageReaderTests PROPERTIES FIXTURES_REQUIRED "AnalysisPackageFixtures;BenchmarkHistoryFixtures")
    qt_add_executable(SettingsStoreTests MANUAL_FINALIZATION
        "${PROJECT_SOURCE_DIR}/tests/desktop/SettingsStoreTests.cpp"
        ${AIME_SETTINGS_SOURCES})
    target_link_libraries(SettingsStoreTests PRIVATE Qt6::Core Qt6::Test aime_config aime_runtime MINIZIP::minizip)
    target_include_directories(SettingsStoreTests PRIVATE services "${AIME_NLOHMANN_JSON_INCLUDE_DIR}")
    target_compile_definitions(SettingsStoreTests PRIVATE
        "AIME_PROFILE_TEMPLATE=\"${PROJECT_SOURCE_DIR}/defaults/profile.template.json\""
        "AIME_SETTINGS_TEMPLATE=\"${PROJECT_SOURCE_DIR}/defaults/settings.template.json\"")
    set_target_properties(SettingsStoreTests PROPERTIES WIN32_EXECUTABLE FALSE
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tests")
    aime_compile_options(SettingsStoreTests)
    qt_finalize_executable(SettingsStoreTests)
    add_test(NAME SettingsStoreTests COMMAND SettingsStoreTests -o -,txt)
    qt_add_executable(ConfigurationServiceTests MANUAL_FINALIZATION
        "${PROJECT_SOURCE_DIR}/tests/desktop/ConfigurationServiceTests.cpp" ${AIME_SETTINGS_SOURCES})
    target_link_libraries(ConfigurationServiceTests PRIVATE Qt6::Core Qt6::Test aime_runtime aime_config MINIZIP::minizip)
    target_include_directories(ConfigurationServiceTests PRIVATE services "${AIME_NLOHMANN_JSON_INCLUDE_DIR}")
    target_compile_definitions(ConfigurationServiceTests PRIVATE
        "AIME_LEGACY_PROFILE=\"${AIME_PROJECT_ROOT}/docs/baseline/fixtures/default_profile.json\"")
    set_target_properties(ConfigurationServiceTests PROPERTIES WIN32_EXECUTABLE FALSE
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tests")
    aime_compile_options(ConfigurationServiceTests)
    qt_finalize_executable(ConfigurationServiceTests)
    add_test(NAME ConfigurationServiceTests COMMAND ConfigurationServiceTests -o -,txt)
    qt_add_executable(ProfileCoordinatorTests MANUAL_FINALIZATION
        "${PROJECT_SOURCE_DIR}/tests/desktop/ProfileCoordinatorTests.cpp"
        ${AIME_DESKTOP_UI_SOURCES})
    target_link_libraries(ProfileCoordinatorTests PRIVATE Qt6::Widgets Qt6::Network Qt6::Test aime_runtime aime_config MINIZIP::minizip)
    target_include_directories(ProfileCoordinatorTests PRIVATE services models "${AIME_NLOHMANN_JSON_INCLUDE_DIR}")
    target_compile_definitions(ProfileCoordinatorTests PRIVATE
        "AIME_BENCHMARK_RUNTIME=\"${AIME_PROJECT_ROOT}/shared/runtime/r2\""
        "AIME_ARCHIVE_FIXTURES=\"${CMAKE_BINARY_DIR}/archive-fixtures\""
        "AIME_LEGACY_PROFILE=\"${AIME_PROJECT_ROOT}/docs/baseline/fixtures/default_profile.json\""
        "AIME_BENCHMARK_SAMPLES=\"${PROJECT_SOURCE_DIR}/benchmark/contracts/samples/1.0.0/definition.json\"")
    set_target_properties(ProfileCoordinatorTests PROPERTIES WIN32_EXECUTABLE FALSE
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tests")
    aime_compile_options(ProfileCoordinatorTests)
    aime_desktop_resources(ProfileCoordinatorTests)
    qt_finalize_executable(ProfileCoordinatorTests)
    add_test(NAME ProfileCoordinatorTests COMMAND ProfileCoordinatorTests -o -,txt
        -o "${CMAKE_BINARY_DIR}/tests/ProfileCoordinatorTests-results.xml,xunitxml")
    set_tests_properties(ProfileCoordinatorTests PROPERTIES FIXTURES_REQUIRED AnalysisPackageFixtures)
    qt_add_executable(RuntimeStateModelTests MANUAL_FINALIZATION
        "${PROJECT_SOURCE_DIR}/tests/desktop/RuntimeStateModelTests.cpp"
        models/RuntimeStateModel.cpp models/RuntimeStateModel.hpp)
    target_link_libraries(RuntimeStateModelTests PRIVATE Qt6::Core Qt6::Test aime_runtime)
    target_include_directories(RuntimeStateModelTests PRIVATE models "${AIME_NLOHMANN_JSON_INCLUDE_DIR}")
    target_compile_definitions(RuntimeStateModelTests PRIVATE
        "AIME_STATE_FIXTURE_FILE=\"${PROJECT_SOURCE_DIR}/tests/fixtures/v2/runtime-status.json\"")
    set_target_properties(RuntimeStateModelTests PROPERTIES WIN32_EXECUTABLE FALSE
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tests")
    aime_compile_options(RuntimeStateModelTests)
    qt_finalize_executable(RuntimeStateModelTests)
    add_test(NAME RuntimeStateModelTests COMMAND RuntimeStateModelTests -o -,txt)
    qt_add_executable(AppControllerHarness MANUAL_FINALIZATION
        "${PROJECT_SOURCE_DIR}/tests/desktop/AppControllerHarness.cpp" ${AIME_DESKTOP_UI_SOURCES})
    target_link_libraries(AppControllerHarness PRIVATE Qt6::Widgets Qt6::Network Qt6::Test aime_runtime aime_config MINIZIP::minizip)
    target_include_directories(AppControllerHarness PRIVATE app "${AIME_NLOHMANN_JSON_INCLUDE_DIR}")
    set_target_properties(AppControllerHarness PROPERTIES WIN32_EXECUTABLE FALSE
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tests")
    aime_compile_options(AppControllerHarness)
    aime_desktop_resources(AppControllerHarness)
    qt_finalize_executable(AppControllerHarness)
    qt_add_executable(ProfileStartupHarness MANUAL_FINALIZATION
        "${PROJECT_SOURCE_DIR}/tests/desktop/ProfileStartupHarness.cpp" ${AIME_DESKTOP_UI_SOURCES})
    target_link_libraries(ProfileStartupHarness PRIVATE Qt6::Widgets Qt6::Network Qt6::Test aime_runtime aime_config MINIZIP::minizip)
    target_include_directories(ProfileStartupHarness PRIVATE app "${AIME_NLOHMANN_JSON_INCLUDE_DIR}")
    set_target_properties(ProfileStartupHarness PROPERTIES WIN32_EXECUTABLE FALSE
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tests")
    aime_compile_options(ProfileStartupHarness)
    aime_desktop_resources(ProfileStartupHarness)
    qt_finalize_executable(ProfileStartupHarness)
    qt_add_executable(BenchmarkWorkflowHarness MANUAL_FINALIZATION
        "${PROJECT_SOURCE_DIR}/tests/desktop/BenchmarkWorkflowHarness.cpp" ${AIME_DESKTOP_UI_SOURCES})
    target_link_libraries(BenchmarkWorkflowHarness PRIVATE Qt6::Widgets Qt6::Network Qt6::Test aime_runtime aime_config MINIZIP::minizip)
    target_include_directories(BenchmarkWorkflowHarness PRIVATE app "${AIME_NLOHMANN_JSON_INCLUDE_DIR}")
    set_target_properties(BenchmarkWorkflowHarness PROPERTIES WIN32_EXECUTABLE FALSE
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tests")
    aime_compile_options(BenchmarkWorkflowHarness)
    aime_desktop_resources(BenchmarkWorkflowHarness)
    qt_finalize_executable(BenchmarkWorkflowHarness)
    add_test(NAME BenchmarkWorkflowIntegrationChecks COMMAND
        "${AIME_PROJECT_ROOT}/shared/runtime/r2/python/python.exe" -I -B -X utf8
        "${PROJECT_SOURCE_DIR}/tests/desktop/BenchmarkWorkflowIntegrationChecks.py")
    set_tests_properties(BenchmarkWorkflowIntegrationChecks PROPERTIES TIMEOUT 540 LABELS integration)
    qt_add_executable(ControlClientTests MANUAL_FINALIZATION
        "${PROJECT_SOURCE_DIR}/tests/desktop/ControlClientTests.cpp"
        app/AppController.cpp app/AppController.hpp ${AIME_SETTINGS_SOURCES}
        services/BenchmarkCoordinator.cpp services/BenchmarkCoordinator.hpp
        services/ControlClient.cpp services/ControlClient.hpp
        services/WindowsChildProcess.cpp services/CoreSupervisor.cpp services/CoreSupervisor.hpp)
    target_link_libraries(ControlClientTests PRIVATE Qt6::Core Qt6::Network Qt6::Test aime_runtime aime_config MINIZIP::minizip)
    target_include_directories(ControlClientTests PRIVATE services "${AIME_NLOHMANN_JSON_INCLUDE_DIR}")
    target_compile_definitions(ControlClientTests PRIVATE
        "AIME_CONTROL_FIXTURE_ROOT=\"${CMAKE_BINARY_DIR}/control-fixtures\""
        "AIME_PROCESS_TEST_CHILD=\"${CMAKE_BINARY_DIR}/tests/ProcessTestChild.exe\""
        "AIME_CONTROL_VECTORS_FILE=\"${PROJECT_SOURCE_DIR}/tests/fixtures/v2/basic-control-vectors.json\"")
    set_target_properties(ControlClientTests PROPERTIES WIN32_EXECUTABLE FALSE
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tests")
    aime_compile_options(ControlClientTests)
    qt_finalize_executable(ControlClientTests)
    add_test(NAME ControlClientTests COMMAND ControlClientTests
        -o "${CMAKE_BINARY_DIR}/tests/ControlClientTests.xml,xml" -o -,txt)
    add_executable(ProcessTestChild "${PROJECT_SOURCE_DIR}/tests/desktop/ProcessTestChild.cpp" services/WindowsChildProcess.cpp)
    target_link_libraries(ProcessTestChild PRIVATE aime_runtime)
    target_include_directories(ProcessTestChild PRIVATE services "${AIME_NLOHMANN_JSON_INCLUDE_DIR}")
    set_target_properties(ProcessTestChild PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tests")
    aime_compile_options(ProcessTestChild)
    qt_add_executable(ProcessSupervisionTests MANUAL_FINALIZATION
        "${PROJECT_SOURCE_DIR}/tests/desktop/ProcessSupervisionTests.cpp"
        services/WindowsChildProcess.cpp services/CoreSupervisor.cpp services/CoreSupervisor.hpp)
    target_link_libraries(ProcessSupervisionTests PRIVATE Qt6::Core Qt6::Test aime_runtime)
    target_include_directories(ProcessSupervisionTests PRIVATE services "${AIME_NLOHMANN_JSON_INCLUDE_DIR}")
    target_compile_definitions(ProcessSupervisionTests PRIVATE
        "AIME_PROCESS_TEST_CHILD=\"${CMAKE_BINARY_DIR}/tests/ProcessTestChild.exe\""
        "AIME_PROCESS_FIXTURE_ROOT=\"${CMAKE_BINARY_DIR}/process-fixtures\"")
    set_target_properties(ProcessSupervisionTests PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tests")
    add_dependencies(ProcessSupervisionTests ProcessTestChild)
    add_dependencies(ControlClientTests ProcessTestChild)
    aime_compile_options(ProcessSupervisionTests)
    qt_finalize_executable(ProcessSupervisionTests)
    add_test(NAME ProcessSupervisionTests COMMAND ProcessSupervisionTests)
    qt_add_executable(AIMeDesktopTests MANUAL_FINALIZATION
        "${PROJECT_SOURCE_DIR}/tests/desktop/GuiShellTests.cpp" ${AIME_DESKTOP_UI_SOURCES})
    target_link_libraries(AIMeDesktopTests PRIVATE Qt6::Widgets Qt6::Network Qt6::Test aime_runtime aime_config MINIZIP::minizip)
    target_include_directories(AIMeDesktopTests PRIVATE "${AIME_NLOHMANN_JSON_INCLUDE_DIR}")
    target_compile_definitions(AIMeDesktopTests PRIVATE
        "AIME_GUI_TEST_ARTIFACT_DIR=\"${CMAKE_BINARY_DIR}/tests\""
        "AIME_ARCHIVE_FIXTURES=\"${CMAKE_BINARY_DIR}/archive-fixtures\"")
    add_dependencies(AIMeDesktopTests ProcessTestChild)
    target_compile_definitions(AIMeDesktopTests PRIVATE
        "AIME_PROCESS_TEST_CHILD=\"${CMAKE_BINARY_DIR}/tests/ProcessTestChild.exe\"")
    target_compile_definitions(AIMeDesktopTests PRIVATE
        "AIME_CONTEXT_FIXTURE_ROOT=\"${CMAKE_BINARY_DIR}/context-fixtures\"")
    target_compile_definitions(AIMeDesktopTests PRIVATE
        "AIME_STATE_FIXTURE_FILE=\"${PROJECT_SOURCE_DIR}/tests/fixtures/v2/runtime-status.json\"")
    set_target_properties(AIMeDesktopTests PROPERTIES
        WIN32_EXECUTABLE FALSE
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tests")
    aime_compile_options(AIMeDesktopTests)
    aime_desktop_resources(AIMeDesktopTests)
    qt_finalize_executable(AIMeDesktopTests)
    add_test(NAME AIMeDesktopTests COMMAND AIMeDesktopTests -platform windows
        -o "${CMAKE_BINARY_DIR}/tests/AIMeDesktopTests-results.xml,xunitxml")
    set_tests_properties(AIMeDesktopTests PROPERTIES FIXTURES_REQUIRED "RuntimeContextFixtures;AnalysisPackageFixtures")
    foreach(scale IN ITEMS 1 1.5 2)
        add_test(NAME "UIAcceptanceDpi${scale}" COMMAND AIMeDesktopTests -platform windows
            uiAcceptanceMatrix mixedScreens connectionAndErrorStates themeRestoreAndIdempotence checkBoxBoundaryAndKeyboard benchmarkHistoricalOverviewLayoutAndKeyboard
            densePagesKeepContentWithinViewport secondaryActionsKeepIntrinsicWidthsAndTechnicalDetails narrowParameterColumnsFollowFilterViewport
            workingAreaKeepsFourParameterRowsAndKeyboardTools parameterDetailsButtonFollowsSelectionAndKeepsDraft
            -o "${CMAKE_BINARY_DIR}/tests/A28-Dpi${scale}.xml,xunitxml")
        set_tests_properties("UIAcceptanceDpi${scale}" PROPERTIES
            ENVIRONMENT "AIME_EXPECT_DPR=${scale};AIME_UI_MATRIX_LABEL=dpi${scale}"
            FIXTURES_REQUIRED AnalysisPackageFixtures)
    endforeach()
    add_test(NAME UIAcceptanceMixedDpi COMMAND AIMeDesktopTests -platform windows mixedScreens
        -o "${CMAKE_BINARY_DIR}/tests/A28-MixedDpi.xml,xunitxml")
    set_tests_properties(UIAcceptanceMixedDpi PROPERTIES
        ENVIRONMENT "QT_SCREEN_SCALE_FACTORS=1\;2;AIME_UI_MATRIX_LABEL=mixed")
    qt_add_executable(ParameterEditModelTests MANUAL_FINALIZATION
        "${PROJECT_SOURCE_DIR}/tests/desktop/ParameterEditModelTests.cpp"
        models/ParameterEditModel.cpp models/ParameterEditModel.hpp
        models/ParameterTableModel.cpp models/ParameterTableModel.hpp
        ui/ParameterValueDelegate.cpp ui/ParameterValueDelegate.hpp)
    target_link_libraries(ParameterEditModelTests PRIVATE Qt6::Core Qt6::Gui Qt6::Widgets Qt6::Test aime_config aime_runtime)
    target_include_directories(ParameterEditModelTests PRIVATE models ui "${AIME_NLOHMANN_JSON_INCLUDE_DIR}")
    target_compile_definitions(ParameterEditModelTests PRIVATE
        "AIME_PARAMETER_MANIFEST=\"${PROJECT_SOURCE_DIR}/TRACKING_PARAMETERS.json\"")
    set_target_properties(ParameterEditModelTests PROPERTIES WIN32_EXECUTABLE FALSE
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tests")
    aime_compile_options(ParameterEditModelTests)
    aime_desktop_resources(ParameterEditModelTests)
    qt_finalize_executable(ParameterEditModelTests)
    add_test(NAME ParameterEditModelTests COMMAND ParameterEditModelTests -o -,txt)
    qt_add_executable(DataMigrationTests MANUAL_FINALIZATION
        "${PROJECT_SOURCE_DIR}/tests/desktop/DataMigrationTests.cpp" services/DataMigration.cpp)
    target_link_libraries(DataMigrationTests PRIVATE Qt6::Core aime_runtime aime_config)
    target_include_directories(DataMigrationTests PRIVATE services "${AIME_NLOHMANN_JSON_INCLUDE_DIR}")
    target_compile_definitions(DataMigrationTests PRIVATE
        "AIME_CONTEXT_FIXTURE_ROOT=\"${CMAKE_BINARY_DIR}/context-fixtures\""
        "AIME_PROFILE_TEMPLATE=\"${PROJECT_SOURCE_DIR}/defaults/profile.template.json\"")
    set_target_properties(DataMigrationTests PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tests")
    aime_compile_options(DataMigrationTests)
    qt_finalize_executable(DataMigrationTests)
    add_test(NAME DataMigrationTests COMMAND DataMigrationTests)
    set_tests_properties(DataMigrationTests PROPERTIES FIXTURES_REQUIRED RuntimeContextFixtures)
endif()
