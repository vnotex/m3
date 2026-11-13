find_package(Qt${QT_DEFAULT_MAJOR_VERSION} ${_m3_qt_min_version} REQUIRED COMPONENTS LinguistTools)
set(M3_TS_FILES
    translations/m3_zh_CN.ts
    translations/m3_ja.ts
    translations/m3_ko.ts)
set_source_files_properties(${M3_TS_FILES} PROPERTIES
    OUTPUT_LOCATION "${CMAKE_CURRENT_BINARY_DIR}/translations")
qt_add_translation(M3_QM_FILES ${M3_TS_FILES})

# Catalog updates are deliberate; ordinary builds only compile into the build tree.
add_custom_target(m3_update_translations
    COMMAND Qt${QT_DEFAULT_MAJOR_VERSION}::lupdate
        -I "${PROJECT_SOURCE_DIR}/include"
        -locations relative -no-obsolete
        "${CMAKE_CURRENT_SOURCE_DIR}" "${PROJECT_SOURCE_DIR}/include/m3/qt"
        -ts ${M3_TS_FILES}
    WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
    COMMENT "Updating m3 translation catalogs"
    VERBATIM)

if(M3_BUILD_SHARED)
    add_library(m3qt SHARED)
    target_compile_definitions(m3qt PRIVATE M3_QT_BUILD_DLL)
else()
    add_library(m3qt STATIC)
    target_compile_definitions(m3qt PUBLIC M3_QT_STATIC)
endif()
target_sources(m3qt PRIVATE
    ${M3_QM_FILES}
    ../../include/m3/qt/editor.h
    ../../include/m3/qt/emoji_line_edit.h
    ../../include/m3/qt/export.h
    presentation.h
    mindmap_controller.h
    mindmap_controller.cpp
    mindmap_view.h
    mindmap_view.cpp
    editor.cpp
    html_export.h
    html_export.cpp
    emoji_line_edit.cpp
    m3_resources.qrc)
add_library(m3::qt_editor ALIAS m3qt)
target_link_libraries(m3qt PUBLIC Qt${QT_DEFAULT_MAJOR_VERSION}::Widgets PRIVATE m3::core)
target_include_directories(m3qt PUBLIC
    $<BUILD_INTERFACE:${PROJECT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>)
target_include_directories(m3qt SYSTEM PRIVATE ../../third_party)
target_compile_features(m3qt PUBLIC cxx_std_17)
m3_target_defaults(m3qt)
set_target_properties(m3qt PROPERTIES EXPORT_NAME qt_editor
    AUTOMOC ON AUTORCC ON CXX_STANDARD 17 CXX_STANDARD_REQUIRED YES CXX_EXTENSIONS NO
    POSITION_INDEPENDENT_CODE ON C_VISIBILITY_PRESET hidden CXX_VISIBILITY_PRESET hidden
    VISIBILITY_INLINES_HIDDEN YES)

if(APPLE)
    set_target_properties(m3qt PROPERTIES INSTALL_RPATH "@loader_path")
elseif(UNIX)
    set_target_properties(m3qt PROPERTIES INSTALL_RPATH "$ORIGIN")
endif()
if(M3_INSTALL)
    install(TARGETS m3qt EXPORT m3QtTargets
        RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
        LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
        ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR})
    install(FILES ${M3_QM_FILES} DESTINATION ${CMAKE_INSTALL_DATADIR}/m3/translations)
    install(FILES ../../include/m3/qt/editor.h
        ../../include/m3/qt/emoji_line_edit.h
        ../../include/m3/qt/export.h
        DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/m3/qt)
    install(EXPORT m3QtTargets NAMESPACE m3:: DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/m3)
endif()

if(M3_BUILD_QT_DEMO)
    find_package(Qt${QT_DEFAULT_MAJOR_VERSION} ${_m3_qt_min_version} REQUIRED COMPONENTS Network)
    add_executable(m3_qt_demo
        ../../examples/qt_demo.cpp
        ../../examples/qt_demo_window.h
        ../../examples/qt_demo_window.cpp)
    target_link_libraries(m3_qt_demo PRIVATE m3::qt_editor Qt${QT_DEFAULT_MAJOR_VERSION}::Network)
    m3_target_defaults(m3_qt_demo)
    set_target_properties(m3_qt_demo PROPERTIES
        CXX_STANDARD 17 CXX_STANDARD_REQUIRED YES CXX_EXTENSIONS NO)
    if(APPLE)
        set_target_properties(m3_qt_demo PROPERTIES INSTALL_RPATH "@loader_path/../${CMAKE_INSTALL_LIBDIR}")
    elseif(UNIX)
        set_target_properties(m3_qt_demo PROPERTIES INSTALL_RPATH "$ORIGIN/../${CMAKE_INSTALL_LIBDIR}")
    endif()
    if(M3_INSTALL)
        install(TARGETS m3_qt_demo RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
        if(WIN32 AND QT_DEFAULT_MAJOR_VERSION EQUAL 6)
            qt_generate_deploy_app_script(TARGET m3_qt_demo OUTPUT_SCRIPT _m3_qt_deploy_script)
            # Qt's deploy helper requires an absolute prefix, unlike cmake --install.
            install(CODE [[get_filename_component(CMAKE_INSTALL_PREFIX "${CMAKE_INSTALL_PREFIX}" ABSOLUTE)]])
            install(SCRIPT "${_m3_qt_deploy_script}")
        endif()
    endif()
endif()
