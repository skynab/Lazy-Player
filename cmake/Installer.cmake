# Gathers the program's files, lists them for the uninstaller, and runs NSIS.
set(STAGE "${BUILD_DIR}/installer-files")
file(REMOVE_RECURSE "${STAGE}")
execute_process(COMMAND "${CMAKE_COMMAND}" --install "${BUILD_DIR}" --prefix "${STAGE}" --component app
  OUTPUT_QUIET COMMAND_ERROR_IS_FATAL ANY)
file(GLOB files RELATIVE "${STAGE}" "${STAGE}/*")
# The uninstaller deletes exactly these, never a whole folder that may hold something else.
set(list "")
foreach(file IN LISTS files)
  string(APPEND list "Delete \"$INSTDIR\\${file}\"\n")
endforeach()
file(WRITE "${BUILD_DIR}/installer-files.nsh" "${list}")
file(MAKE_DIRECTORY "${BUILD_DIR}/packages")
# NSIS only understands Windows paths.
file(TO_NATIVE_PATH "${STAGE}" stage)
file(TO_NATIVE_PATH "${BUILD_DIR}/installer-files.nsh" files)
file(TO_NATIVE_PATH "${BUILD_DIR}/packages/LazyPlayer-${VERSION}-windows-setup.exe" out)
file(TO_NATIVE_PATH "${SCRIPT}" script)
execute_process(COMMAND "${MAKENSIS}" -V2 -WX "-DVERSION=${VERSION}" "-DSTAGE=${stage}" "-DFILES=${files}"
  "-DOUT=${out}" "${script}" COMMAND_ERROR_IS_FATAL ANY)
