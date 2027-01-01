list(APPEND _livemix_mac_app_options DOCUMENT_EXTENSIONS livemix lmrec)

function(livemix_configure_desktop target)
    target_sources(LiveMixCore INTERFACE livemix/src/desktop/GlobalHotkeysMac.mm)
    target_link_libraries(LiveMixCore INTERFACE "-framework Carbon")
    target_sources(LiveMixUI INTERFACE livemix/src/desktop/LoginItem.cpp livemix/src/desktop/LoginItemMac.mm)
    target_link_libraries(LiveMixUI INTERFACE "-framework ServiceManagement" "-framework DiskArbitration")

    juce_add_binary_data(LiveMixMenuIcon HEADER_NAME LiveMixMenuIcon.h NAMESPACE LiveMixMenuIcon
        SOURCES livemix/assets/menubar_on_template.png)
    target_link_libraries(${target} PRIVATE LiveMixMenuIcon)
    target_sources(${target} PRIVATE livemix/src/desktop/MacWindow.mm)

    foreach(language IN ITEMS ko en ja)
        set(strings "livemix/i18n/${language}.lproj/InfoPlist.strings")
        set_source_files_properties("${strings}" PROPERTIES MACOSX_PACKAGE_LOCATION "Resources/${language}.lproj")
        target_sources(${target} PRIVATE "${strings}")
    endforeach()
endfunction()
