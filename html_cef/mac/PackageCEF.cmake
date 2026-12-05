set(host_app "bin/chromium/HL2SB Chromium.app")
set(frameworks "${host_app}/Contents/Frameworks")
set(framework_name "Chromium Embedded Framework")
set(framework_package "${framework_name}.framework")
set(framework_source "${CEF_BINARY_DIR_RELEASE}/${framework_package}")
set(framework_destination "${frameworks}/${framework_package}")

if(NOT EXISTS "${framework_source}/${framework_name}")
  message(FATAL_ERROR "Missing CEF framework in ${CEF_BINARY_DIR_RELEASE}")
endif()
execute_process(COMMAND lipo -archs "${framework_source}/${framework_name}"
  OUTPUT_VARIABLE framework_arch OUTPUT_STRIP_TRAILING_WHITESPACE COMMAND_ERROR_IS_FATAL ANY)
if(NOT framework_arch STREQUAL "arm64")
  message(FATAL_ERROR "The CEF framework must target ARM64, got '${framework_arch}'")
endif()

add_library(html_cef SHARED cef_backend.cpp mac_cef_host.mm)
target_include_directories(html_cef PRIVATE "${CEF_ROOT}" "${CMAKE_CURRENT_SOURCE_DIR}/../public")
target_compile_definitions(html_cef PRIVATE ${CEF_COMPILER_DEFINES})
target_link_libraries(html_cef PRIVATE libcef_dll_wrapper ${CEF_STANDARD_LIBS})
set_target_properties(html_cef PROPERTIES CXX_VISIBILITY_PRESET hidden OBJCXX_VISIBILITY_PRESET hidden)
install(TARGETS html_cef LIBRARY DESTINATION bin/chromium)

foreach(helper_suffix IN LISTS CEF_HELPER_APP_SUFFIXES)
  string(REPLACE ":" ";" parts "${helper_suffix}")
  list(GET parts 0 app_suffix)
  list(GET parts 1 target_suffix)
  list(GET parts 2 bundle_suffix)
  set(helper "html_cef_helper${target_suffix}")
  add_executable(${helper} MACOSX_BUNDLE helper.cpp)
  target_include_directories(${helper} PRIVATE "${CEF_ROOT}")
  target_compile_definitions(${helper} PRIVATE ${CEF_COMPILER_DEFINES})
  target_link_libraries(${helper} PRIVATE libcef_dll_wrapper ${CEF_STANDARD_LIBS})
  set_target_properties(${helper} PROPERTIES
    OUTPUT_NAME "HL2SB Chromium Helper${app_suffix}"
    MACOSX_BUNDLE_INFO_PLIST "${CMAKE_CURRENT_LIST_DIR}/HelperInfo.plist.in"
    MACOSX_BUNDLE_GUI_IDENTIFIER "org.hl2sb.chromium.helper${bundle_suffix}")
  install(TARGETS ${helper} BUNDLE DESTINATION "${frameworks}")
endforeach()

install(FILES "${CMAKE_CURRENT_LIST_DIR}/HostInfo.plist"
  DESTINATION "${host_app}/Contents" RENAME Info.plist)

# The SDK distributes a flat framework. Preserve its binaries and resources
# and lay them out as the versioned framework expected by Chromium on macOS.
install(DIRECTORY "${framework_source}/" DESTINATION "${framework_destination}/Versions/A"
  USE_SOURCE_PERMISSIONS)
install(CODE "
  set(framework \"\$ENV{DESTDIR}\${CMAKE_INSTALL_PREFIX}/${framework_destination}\")
  foreach(entry IN ITEMS \"${framework_name}\" Libraries Resources)
    file(CREATE_LINK \"Versions/A/\${entry}\" \"\${framework}/\${entry}\" SYMBOLIC)
  endforeach()
  file(CREATE_LINK \"A\" \"\${framework}/Versions/Current\" SYMBOLIC)
")

install(FILES "${CEF_ROOT}/LICENSE.txt" "${CEF_ROOT}/CREDITS.html" DESTINATION bin/chromium)
