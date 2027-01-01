# What goes into the packages that people install, and how each one is made.
#   Windows: "cmake --build --preset release --target installer" (needs NSIS), or "package" for a zip
#   macOS:   "--target package" makes a disk image
#   Linux:   "--target package" makes a .deb
if(POLICY CMP0207)
  cmake_policy(SET CMP0207 NEW)  # paths have forward slashes when they are compared
endif()
set(CMAKE_INSTALL_DEFAULT_COMPONENT_NAME app)
set(PACKAGE_DOCS "${CMAKE_SOURCE_DIR}/LICENSE" "${CMAKE_SOURCE_DIR}/THIRD_PARTY_NOTICES.md" "${CMAKE_SOURCE_DIR}/docs/GUIDE.md")
set(CPACK_PACKAGE_NAME "Lazy Player")
set(CPACK_PACKAGE_VENDOR "Lazy Player")
set(CPACK_PACKAGE_DESCRIPTION_SUMMARY "At-home music player")
set(CPACK_PACKAGE_HOMEPAGE_URL "https://github.com/skynab/Lazy-Player")
set(CPACK_PACKAGE_DIRECTORY "${CMAKE_BINARY_DIR}/packages")
set(CPACK_COMPONENTS_ALL app)
set(CPACK_ARCHIVE_COMPONENT_INSTALL ON)
set(CPACK_COMPONENTS_GROUPING ALL_COMPONENTS_IN_ONE)

if(WIN32)
  install(TARGETS lazyplayer lazyplayer_window RUNTIME_DEPENDENCY_SET needed RUNTIME DESTINATION .)
  install(RUNTIME_DEPENDENCY_SET needed
    PRE_EXCLUDE_REGEXES "^api-ms-" "^ext-ms-" "^msvcp" "^vcruntime"
    POST_EXCLUDE_REGEXES "[/\\\\][Ss][Yy][Ss][Tt][Ee][Mm]32[/\\\\]"
    DIRECTORIES "${VCPKG_INSTALLED_DIR}/${VCPKG_TARGET_TRIPLET}/bin"
    RUNTIME DESTINATION .)
  # Microsoft's C++ runtime, because a new computer may not have it.
  set(CMAKE_INSTALL_SYSTEM_RUNTIME_DESTINATION .)
  set(CMAKE_INSTALL_SYSTEM_RUNTIME_COMPONENT app)
  include(InstallRequiredSystemLibraries)
  install(FILES ${PACKAGE_DOCS} DESTINATION .)
  set(CPACK_GENERATOR ZIP)
  set(CPACK_PACKAGE_FILE_NAME "LazyPlayer-${PROJECT_VERSION}-windows-portable")

  find_program(MAKENSIS_EXECUTABLE makensis PATHS "$ENV{ProgramFiles\(x86\)}/NSIS" "$ENV{ProgramFiles}/NSIS")
  if(MAKENSIS_EXECUTABLE)
    add_custom_target(installer
      COMMAND "${CMAKE_COMMAND}" -DBUILD_DIR=${CMAKE_BINARY_DIR} -DVERSION=${PROJECT_VERSION}
              -DMAKENSIS=${MAKENSIS_EXECUTABLE} -DSCRIPT=${CMAKE_SOURCE_DIR}/packaging/windows/installer.nsi
              -P "${CMAKE_SOURCE_DIR}/cmake/Installer.cmake"
      COMMENT "Making the Windows installer" VERBATIM)
    add_dependencies(installer lazyplayer lazyplayer_window)
  endif()

elseif(APPLE)
  set(ICON "${CMAKE_SOURCE_DIR}/packaging/macos/icon.icns")
  target_sources(lazyplayer PRIVATE "${ICON}")
  set_source_files_properties("${ICON}" PROPERTIES MACOSX_PACKAGE_LOCATION Resources)
  set_target_properties(lazyplayer PROPERTIES
    MACOSX_BUNDLE ON OUTPUT_NAME "Lazy Player"
    MACOSX_BUNDLE_INFO_PLIST "${CMAKE_SOURCE_DIR}/packaging/macos/Info.plist.in"
    INSTALL_RPATH "@executable_path/../Frameworks")
  set(APP "Lazy Player.app")
  install(TARGETS lazyplayer RUNTIME_DEPENDENCY_SET needed BUNDLE DESTINATION .)
  install(RUNTIME_DEPENDENCY_SET needed
    PRE_EXCLUDE_REGEXES "^/usr/lib/" "^/System/"
    POST_EXCLUDE_REGEXES "^/usr/lib/" "^/System/"
    DIRECTORIES "${VCPKG_INSTALLED_DIR}/${VCPKG_TARGET_TRIPLET}/lib"
    LIBRARY DESTINATION "${APP}/Contents/Frameworks"
    FRAMEWORK DESTINATION "${APP}/Contents/Frameworks")
  install(FILES ${PACKAGE_DOCS} DESTINATION "${APP}/Contents/Resources")
  # Installing changes the program's library paths, which breaks its signature, and Apple
  # silicon refuses to start it then. "-" signs without an Apple developer account.
  install(CODE "execute_process(COMMAND codesign --force --deep --sign -
    \"\$ENV{DESTDIR}\${CMAKE_INSTALL_PREFIX}/${APP}\" COMMAND_ERROR_IS_FATAL ANY)")
  set(CPACK_GENERATOR DragNDrop)
  set(CPACK_DMG_VOLUME_NAME "Lazy Player")
  set(CPACK_PACKAGE_FILE_NAME "LazyPlayer-${PROJECT_VERSION}-macos-${CMAKE_SYSTEM_PROCESSOR}")

else()
  # FFmpeg is the only library that is not inside the program.
  set_target_properties(lazyplayer PROPERTIES INSTALL_RPATH "$ORIGIN/../lib/lazyplayer")
  install(TARGETS lazyplayer RUNTIME_DEPENDENCY_SET needed RUNTIME DESTINATION bin)
  install(RUNTIME_DEPENDENCY_SET needed
    PRE_INCLUDE_REGEXES "^lib(avcodec|avformat|avutil|swresample)\\." PRE_EXCLUDE_REGEXES "."
    DIRECTORIES "${VCPKG_INSTALLED_DIR}/${VCPKG_TARGET_TRIPLET}/lib"
    LIBRARY DESTINATION lib/lazyplayer)
  install(FILES packaging/linux/lazyplayer.desktop DESTINATION share/applications)
  install(FILES packaging/linux/lazyplayer.png DESTINATION share/icons/hicolor/256x256/apps)
  install(FILES ${PACKAGE_DOCS} DESTINATION share/doc/lazyplayer)
  set(CPACK_GENERATOR DEB)
  set(CPACK_PACKAGING_INSTALL_PREFIX /usr)
  set(CPACK_DEBIAN_PACKAGE_NAME lazyplayer)
  set(CPACK_DEBIAN_PACKAGE_MAINTAINER "Lazy Player <noreply@github.com>")
  set(CPACK_DEBIAN_PACKAGE_SECTION sound)
  set(CPACK_DEBIAN_PACKAGE_SHLIBDEPS ON)
  set(CPACK_DEBIAN_PACKAGE_SHLIBDEPS_PRIVATE_DIRS "${VCPKG_INSTALLED_DIR}/${VCPKG_TARGET_TRIPLET}/lib")
  set(CPACK_PACKAGE_FILE_NAME "LazyPlayer-${PROJECT_VERSION}-linux-${CMAKE_SYSTEM_PROCESSOR}")
endif()

include(CPack)
