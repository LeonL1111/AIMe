set(AIME_DESKTOP_UI_SOURCES
    app/MainWindow.cpp
    app/MainWindow.hpp
    ui/Pages.cpp
    ui/Pages.hpp
    ui/Theme.cpp
    ui/Theme.hpp
    services/PathService.cpp
    services/PathService.hpp)

function(aime_desktop_resources target)
    qt_add_resources(${target} "${target}_resources"
        PREFIX "/aime"
        FILES resources/theme.qss)
endfunction()

qt_add_executable(AIMeDesktop MANUAL_FINALIZATION WIN32 app/main.cpp ${AIME_DESKTOP_UI_SOURCES})
target_link_libraries(AIMeDesktop PRIVATE Qt6::Core Qt6::Gui Qt6::Widgets Qt6::Network
    aime_config aime_runtime MINIZIP::minizip spdlog::spdlog)
set_target_properties(AIMeDesktop PROPERTIES OUTPUT_NAME AIMe
    AUTORCC ON RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin/desktop")
aime_compile_options(AIMeDesktop)
aime_desktop_resources(AIMeDesktop)
aime_component_metadata(AIMeDesktop desktop)
qt_finalize_executable(AIMeDesktop)

if(BUILD_TESTING)
    find_package(Qt6 6.11.3 EXACT REQUIRED COMPONENTS Test)
    qt_add_executable(AIMeDesktopTests MANUAL_FINALIZATION
        "${PROJECT_SOURCE_DIR}/tests/desktop/GuiShellTests.cpp" ${AIME_DESKTOP_UI_SOURCES})
    target_link_libraries(AIMeDesktopTests PRIVATE Qt6::Widgets Qt6::Test aime_runtime)
    target_compile_definitions(AIMeDesktopTests PRIVATE
        "AIME_GUI_TEST_ARTIFACT_DIR=\"${CMAKE_BINARY_DIR}/tests\"")
    target_compile_definitions(AIMeDesktopTests PRIVATE
        "AIME_CONTEXT_FIXTURE_ROOT=\"${CMAKE_BINARY_DIR}/context-fixtures\"")
    set_target_properties(AIMeDesktopTests PROPERTIES
        WIN32_EXECUTABLE FALSE
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tests")
    aime_compile_options(AIMeDesktopTests)
    aime_desktop_resources(AIMeDesktopTests)
    qt_finalize_executable(AIMeDesktopTests)
    add_test(NAME AIMeDesktopTests COMMAND AIMeDesktopTests -platform windows)
    set_tests_properties(AIMeDesktopTests PROPERTIES FIXTURES_REQUIRED RuntimeContextFixtures)
endif()
