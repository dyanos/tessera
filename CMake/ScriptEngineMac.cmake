set(TESS_SCRIPT_SIGN_IDENTITY "-" CACHE STRING "Signing identity for the macOS script launcher and service")
add_executable(tess-script-launcher EXCLUDE_FROM_ALL src/macos/script_launcher.cpp)
target_compile_features(tess-script-launcher PRIVATE cxx_std_17)
target_include_directories(tess-script-worker PRIVATE src)
target_link_libraries(tess-script-worker PRIVATE "-framework Security" "-framework CoreFoundation")
foreach(component tess_engine tess-script-worker tess-script-launcher)
    target_compile_options(${component} PRIVATE -fblocks)
endforeach()
set_target_properties(tess_engine tess-script-test PROPERTIES BUILD_RPATH "@loader_path" INSTALL_RPATH "@loader_path")
set_target_properties(tess-script-worker PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/workers/$<CONFIG>")
set(mac_src "${CMAKE_CURRENT_SOURCE_DIR}/src/macos")
set(launcher "$<TARGET_FILE_DIR:tess>/TesseraScript.app")
set(service "${launcher}/Contents/XPCServices/Worker.xpc")
add_custom_target(tess-script-bundle
    COMMAND ${CMAKE_COMMAND} -E make_directory "${launcher}/Contents/MacOS" "${service}/Contents/MacOS"
    COMMAND ${CMAKE_COMMAND} -E copy "${mac_src}/Launcher.plist" "${launcher}/Contents/Info.plist"
    COMMAND ${CMAKE_COMMAND} -E copy "${mac_src}/Worker.plist" "${service}/Contents/Info.plist"
    COMMAND ${CMAKE_COMMAND} -E copy "$<TARGET_FILE:tess-script-launcher>" "${launcher}/Contents/MacOS/TesseraScript"
    COMMAND ${CMAKE_COMMAND} -E copy "$<TARGET_FILE:tess-script-worker>" "${service}/Contents/MacOS/Worker"
    COMMAND /usr/bin/codesign --force --sign "${TESS_SCRIPT_SIGN_IDENTITY}" --options runtime
        --entitlements "${mac_src}/Worker.entitlements" "${service}"
    COMMAND /usr/bin/codesign --force --sign "${TESS_SCRIPT_SIGN_IDENTITY}" --options runtime "${launcher}"
    COMMAND /usr/bin/codesign --verify --strict --deep "${launcher}"
    DEPENDS tess-script-launcher tess-script-worker
    VERBATIM)
add_dependencies(tess_engine tess-script-bundle)
