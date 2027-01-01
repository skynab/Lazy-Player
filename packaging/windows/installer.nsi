; Installs Lazy Player for the current user, so no administrator password is needed.
; Made by "cmake --build --preset release --target installer".
Unicode true
ManifestDPIAware true
SetCompressor /SOLID lzma
RequestExecutionLevel user

!include MUI2.nsh
!include LogicLib.nsh
!include FileFunc.nsh
!include x64.nsh
!include WinVer.nsh

!define KEY "Software\Microsoft\Windows\CurrentVersion\Uninstall\LazyPlayer"
!define RUN "Software\Microsoft\Windows\CurrentVersion\Run"
!define APPROVED "Software\Microsoft\Windows\CurrentVersion\Explorer\StartupApproved\Run"
!define DATA "$LOCALAPPDATA\Lazy Player"
!define APP "Lazy Player.exe"

Name "Lazy Player"
OutFile "${OUT}"
InstallDir "$LOCALAPPDATA\Programs\Lazy Player"
InstallDirRegKey HKCU "${KEY}" "InstallLocation"
BrandingText "Lazy Player ${VERSION}"
VIProductVersion "${VERSION}.0"
VIAddVersionKey "ProductName" "Lazy Player"
VIAddVersionKey "FileDescription" "Lazy Player installer"
VIAddVersionKey "FileVersion" "${VERSION}"
VIAddVersionKey "ProductVersion" "${VERSION}"
VIAddVersionKey "LegalCopyright" "Apache License 2.0"

!define MUI_ICON "..\..\src\desktop\resources\icon.ico"
!define MUI_UNICON "..\..\src\desktop\resources\icon.ico"
!define MUI_COMPONENTSPAGE_NODESC
!define MUI_FINISHPAGE_RUN "$INSTDIR\${APP}"
!insertmacro MUI_PAGE_DIRECTORY
!insertmacro MUI_PAGE_INSTFILES
!insertmacro MUI_PAGE_FINISH
!insertmacro MUI_UNPAGE_COMPONENTS
!insertmacro MUI_UNPAGE_INSTFILES
!insertmacro MUI_LANGUAGE "English"

; Closes a running copy, which may be hidden in the tray. Its files cannot be replaced before that.
!macro CloseApp
  ${If} ${FileExists} "$INSTDIR\lazyplayer.exe"
    ${Do}
      nsExec::Exec '"$INSTDIR\lazyplayer.exe" --quit'
      Pop $0
      ; Also find copies that use another port: a running program's file cannot be opened for writing.
      ClearErrors
      FileOpen $1 "$INSTDIR\${APP}" a
      ${IfNot} ${Errors}
        FileClose $1
        ${ExitDo}
      ${EndIf}
      ${IfNot} ${FileExists} "$INSTDIR\${APP}"
        ${ExitDo}
      ${EndIf}
      MessageBox MB_RETRYCANCEL|MB_ICONEXCLAMATION "Lazy Player is still running. Close it, then choose Retry." /SD IDCANCEL IDRETRY +2
      Abort "Lazy Player is still running."
    ${Loop}
  ${EndIf}
!macroend

Function .onInit
  ${IfNot} ${RunningX64}
  ${OrIfNot} ${AtLeastWin10}
    MessageBox MB_OK|MB_ICONSTOP "Lazy Player needs 64-bit Windows 10 or later." /SD IDOK
    Abort
  ${EndIf}
FunctionEnd

Section
  !insertmacro CloseApp
  ; Removes the files of the version that is there now. The library is not touched.
  ${If} ${FileExists} "$INSTDIR\uninstall.exe"
    ; "/UPDATE" keeps "Start with Windows" as it is.
    ExecWait '"$INSTDIR\uninstall.exe" /S /UPDATE _?=$INSTDIR'
  ${EndIf}

  SetOutPath "$INSTDIR"
  ClearErrors
  File "${STAGE}\*.*"
  ${If} ${Errors}
    Abort "The files could not be written to $INSTDIR."
  ${EndIf}
  WriteUninstaller "$INSTDIR\uninstall.exe"
  CreateShortcut "$SMPROGRAMS\Lazy Player.lnk" "$INSTDIR\${APP}"

  WriteRegStr HKCU "${KEY}" "DisplayName" "Lazy Player"
  WriteRegStr HKCU "${KEY}" "DisplayVersion" "${VERSION}"
  WriteRegStr HKCU "${KEY}" "DisplayIcon" "$INSTDIR\${APP}"
  WriteRegStr HKCU "${KEY}" "Publisher" "Lazy Player"
  WriteRegStr HKCU "${KEY}" "InstallLocation" "$INSTDIR"
  WriteRegStr HKCU "${KEY}" "UninstallString" '"$INSTDIR\uninstall.exe"'
  WriteRegStr HKCU "${KEY}" "QuietUninstallString" '"$INSTDIR\uninstall.exe" /S'
  WriteRegDWORD HKCU "${KEY}" "NoModify" 1
  WriteRegDWORD HKCU "${KEY}" "NoRepair" 1
  ${GetSize} "$INSTDIR" "/S=0K" $0 $1 $2
  IntFmt $0 "0x%08X" $0
  WriteRegDWORD HKCU "${KEY}" "EstimatedSize" "$0"
SectionEnd

Section "un.Lazy Player"
  SectionIn RO
  !insertmacro CloseApp
  !include "${FILES}"
  Delete "$INSTDIR\uninstall.exe"
  RMDir "$INSTDIR"  ; only if it is empty
  Delete "$SMPROGRAMS\Lazy Player.lnk"
  DeleteRegKey HKCU "${KEY}"
  ; "Start with Windows", if it was for this copy.
  ReadRegStr $R0 HKCU "${RUN}" "Lazy Player"
  StrCpy $R1 '"$INSTDIR\'
  StrLen $R2 $R1
  StrCpy $R0 $R0 $R2
  ${GetParameters} $R3
  ClearErrors
  ${GetOptions} $R3 "/UPDATE" $R4
  ${If} ${Errors}
  ${AndIf} $R0 == $R1
    DeleteRegValue HKCU "${RUN}" "Lazy Player"
    DeleteRegValue HKCU "${APPROVED}" "Lazy Player"
  ${EndIf}
SectionEnd

; Not ticked unless the person asks. Music files are never touched.
Section /o "un.My library, playlists and paired devices" UN_DATA
  Delete "${DATA}\library.db"
  Delete "${DATA}\library.db-wal"
  Delete "${DATA}\library.db-shm"
  Delete "${DATA}\session.json"
  Delete "${DATA}\sharing.json"
  Delete "${DATA}\converted\*.flac"
  RMDir "${DATA}\converted"
  RMDir "${DATA}"
  ; The window's own cache.
  RMDir /r "$APPDATA\Lazy Player.exe\EBWebView"
  RMDir "$APPDATA\Lazy Player.exe"
SectionEnd

; "uninstall.exe /S /DELETEDATA" does without questions what ticking the box does.
Function un.onInit
  ${GetParameters} $0
  ClearErrors
  ${GetOptions} $0 "/DELETEDATA" $1
  ${IfNot} ${Errors}
    SectionSetFlags ${UN_DATA} ${SF_SELECTED}
  ${EndIf}
FunctionEnd
