; Installer of NitPlayer, built by package.sh
;
; It installs for the current user, so it needs no administrator rights. It does
; not change which program opens which file: it only makes the player available
; in "Open with" and in the default apps of Windows.
;
; Defined by package.sh: VERSION, STAGE, OUTFILE, ICON, SIDEBAR, and the lists
;   files-install.nsh, files-uninstall.nsh, types-install.nsh, types-uninstall.nsh

Unicode true
Target amd64-unicode
ManifestDPIAware true
RequestExecutionLevel user
!ifdef QUICK
  SetCompressor zlib
!else
  SetCompressor /SOLID lzma
  SetCompressorDictSize 64
!endif

!define NAME "NitPlayer"
!define WEBSITE "https://github.com/bunnykek/NitPlayer"
!define KEY "Software\${NAME}"
!define UNINSTALL_KEY "Software\Microsoft\Windows\CurrentVersion\Uninstall\${NAME}"

Name "${NAME}"
OutFile "${OUTFILE}"
InstallDir "$LOCALAPPDATA\Programs\${NAME}"
InstallDirRegKey HKCU "${KEY}" "InstallDir"
BrandingText "${NAME} ${VERSION}"

VIProductVersion "${VERSION}.0"
VIAddVersionKey "ProductName" "${NAME}"
VIAddVersionKey "ProductVersion" "${VERSION}"
VIAddVersionKey "FileVersion" "${VERSION}"
VIAddVersionKey "FileDescription" "${NAME} setup"
VIAddVersionKey "CompanyName" "NitPlayer authors"
VIAddVersionKey "LegalCopyright" "VideoLAN, VLC and NitPlayer authors, GNU GPL version 2 or later"

!include MUI2.nsh
!include FileFunc.nsh
!include LogicLib.nsh
!include WinVer.nsh
!include x64.nsh

!define MUI_ICON "${ICON}"
!define MUI_UNICON "${ICON}"
!define MUI_ABORTWARNING
!define MUI_WELCOMEFINISHPAGE_BITMAP "${SIDEBAR}"
!define MUI_WELCOMEFINISHPAGE_BITMAP_STRETCH AspectFitHeight
!define MUI_WELCOMEPAGE_TEXT "This will install ${NAME} ${VERSION}, a free and open source player for Dolby Vision, Dolby Atmos and nearly any other video or sound.$\r$\n$\r$\nIt is based on VLC media player and can be installed next to it. It is not affiliated with VideoLAN or Dolby Laboratories.$\r$\n$\r$\nClick Next to continue."
!define MUI_COMPONENTSPAGE_SMALLDESC
!define MUI_FINISHPAGE_RUN "$INSTDIR\NitPlayer.exe"
!define MUI_FINISHPAGE_SHOWREADME
!define MUI_FINISHPAGE_SHOWREADME_NOTCHECKED
!define MUI_FINISHPAGE_SHOWREADME_TEXT "Choose the files that it opens by default"
!define MUI_FINISHPAGE_SHOWREADME_FUNCTION OpenDefaultApps

!insertmacro MUI_PAGE_WELCOME
!insertmacro MUI_PAGE_COMPONENTS
!define MUI_PAGE_CUSTOMFUNCTION_LEAVE CheckFolder
!insertmacro MUI_PAGE_DIRECTORY
!insertmacro MUI_PAGE_INSTFILES
!insertmacro MUI_PAGE_FINISH
!insertmacro MUI_UNPAGE_CONFIRM
!insertmacro MUI_UNPAGE_INSTFILES
!insertmacro MUI_LANGUAGE "English"

; Set by /UPDATE: the files are about to be replaced by another version
Var Update

; A running program cannot be replaced, and cannot be opened for writing either
!macro WaitUntilClosed DIR
  ${Do}
    ${IfNot} ${FileExists} "${DIR}\NitPlayer.exe"
      ${ExitDo}
    ${EndIf}
    ClearErrors
    FileOpen $0 "${DIR}\NitPlayer.exe" a
    ${IfNot} ${Errors}
      FileClose $0
      ${ExitDo}
    ${EndIf}
    MessageBox MB_RETRYCANCEL|MB_ICONEXCLAMATION "${NAME} is running. Close it, then click Retry." /SD IDCANCEL IDRETRY +3
    SetErrorLevel 3
    Abort "${NAME} is running."
  ${Loop}
!macroend

Function .onInit
  ${IfNot} ${RunningX64}
  ${OrIfNot} ${AtLeastWin10}
    MessageBox MB_OK|MB_ICONSTOP "${NAME} needs a 64-bit version of Windows 10 or 11." /SD IDOK
    SetErrorLevel 2
    Abort
  ${EndIf}
FunctionEnd

; This installer has the rights of the user only
Function CheckFolder
  ClearErrors
  CreateDirectory "$INSTDIR"
  GetTempFileName $0 "$INSTDIR"
  ${If} ${Errors}
    RMDir "$INSTDIR"
    MessageBox MB_OK|MB_ICONEXCLAMATION "You cannot write to this folder. Choose another one."
    Abort
  ${EndIf}
  Delete "$0"
  RMDir "$INSTDIR"
FunctionEnd

Function OpenDefaultApps
  ExecShell "open" "ms-settings:defaultapps?registeredAppUser=${NAME}"
FunctionEnd

Section "${NAME} (required)" SecPlayer
  SectionIn RO

  ; Remove the files of the version that is installed, but not the settings
  ReadRegStr $1 HKCU "${KEY}" "InstallDir"
  ${If} $1 != ""
  ${AndIf} ${FileExists} "$1\uninstall.exe"
    !insertmacro WaitUntilClosed "$1"
    DetailPrint "Removing the previous version..."
    ExecWait '"$1\uninstall.exe" /S /UPDATE _?=$1' $2
    ${If} $2 != 0
      SetErrorLevel 4
      Abort "The previous version could not be removed."
    ${EndIf}
    Delete "$1\uninstall.exe"
    RMDir "$1"
  ${EndIf}
  !insertmacro WaitUntilClosed "$INSTDIR"

  !include "files-install.nsh"
  SetOutPath "$INSTDIR"
  WriteUninstaller "$INSTDIR\uninstall.exe"
  CreateShortcut "$SMPROGRAMS\${NAME}.lnk" "$INSTDIR\NitPlayer.exe"

  ; Makes the first start faster
  DetailPrint "Preparing the plugins..."
  nsExec::Exec '"$INSTDIR\vlc-cache-gen.exe" "$INSTDIR\plugins"'
  Pop $0

  WriteRegStr HKCU "${KEY}" "InstallDir" "$INSTDIR"
  WriteRegStr HKCU "${UNINSTALL_KEY}" "DisplayName" "${NAME}"
  WriteRegStr HKCU "${UNINSTALL_KEY}" "DisplayVersion" "${VERSION}"
  WriteRegStr HKCU "${UNINSTALL_KEY}" "DisplayIcon" "$INSTDIR\NitPlayer.exe"
  WriteRegStr HKCU "${UNINSTALL_KEY}" "Publisher" "NitPlayer authors"
  WriteRegStr HKCU "${UNINSTALL_KEY}" "URLInfoAbout" "${WEBSITE}"
  WriteRegStr HKCU "${UNINSTALL_KEY}" "InstallLocation" "$INSTDIR"
  WriteRegStr HKCU "${UNINSTALL_KEY}" "UninstallString" '"$INSTDIR\uninstall.exe"'
  WriteRegStr HKCU "${UNINSTALL_KEY}" "QuietUninstallString" '"$INSTDIR\uninstall.exe" /S'
  WriteRegDWORD HKCU "${UNINSTALL_KEY}" "NoModify" 1
  WriteRegDWORD HKCU "${UNINSTALL_KEY}" "NoRepair" 1
  SectionGetSize ${SecPlayer} $0
  WriteRegDWORD HKCU "${UNINSTALL_KEY}" "EstimatedSize" $0
SectionEnd

Section "Desktop shortcut" SecDesktop
  CreateShortcut "$DESKTOP\${NAME}.lnk" "$INSTDIR\NitPlayer.exe"
SectionEnd

!macro FileType ID DESCRIPTION
  WriteRegStr HKCU "Software\Classes\${NAME}.${ID}" "" "${DESCRIPTION}"
  WriteRegStr HKCU "Software\Classes\${NAME}.${ID}\DefaultIcon" "" '"$INSTDIR\NitPlayer.exe",0'
  WriteRegStr HKCU "Software\Classes\${NAME}.${ID}\shell\open" "" "Play with ${NAME}"
  WriteRegStr HKCU "Software\Classes\${NAME}.${ID}\shell\open\command" "" '"$INSTDIR\NitPlayer.exe" --started-from-file "%1"'
!macroend

; Used by the lists of types
!macro RegisterExtension EXT ID
  WriteRegStr HKCU "${KEY}\Capabilities\FileAssociations" "${EXT}" "${NAME}.${ID}"
  WriteRegStr HKCU "Software\Classes\Applications\NitPlayer.exe\SupportedTypes" "${EXT}" ""
  WriteRegStr HKCU "Software\Classes\${EXT}\OpenWithProgids" "${NAME}.${ID}" ""
!macroend
!macro UnregisterExtension EXT ID
  DeleteRegValue HKCU "Software\Classes\${EXT}\OpenWithProgids" "${NAME}.${ID}"
  DeleteRegKey /ifempty HKCU "Software\Classes\${EXT}\OpenWithProgids"
  DeleteRegKey /ifempty HKCU "Software\Classes\${EXT}"
!macroend

Section "Show in $\"Open with$\"" SecTypes
  !insertmacro FileType "Video" "Video"
  !insertmacro FileType "Audio" "Sound"
  !insertmacro FileType "Playlist" "Playlist"
  WriteRegStr HKCU "Software\Classes\Applications\NitPlayer.exe\shell\open\command" "" '"$INSTDIR\NitPlayer.exe" --started-from-file "%1"'
  WriteRegStr HKCU "${KEY}\Capabilities" "ApplicationName" "${NAME}"
  WriteRegStr HKCU "${KEY}\Capabilities" "ApplicationIcon" "$INSTDIR\NitPlayer.exe,0"
  WriteRegStr HKCU "${KEY}\Capabilities" "ApplicationDescription" "Player for Dolby Vision, Dolby Atmos and nearly any other video or sound"
  WriteRegStr HKCU "Software\RegisteredApplications" "${NAME}" "${KEY}\Capabilities"
  !include "types-install.nsh"
  ${RefreshShellIcons}
SectionEnd

LangString DescPlayer ${LANG_ENGLISH} "The player, with a shortcut in the Start menu."
LangString DescDesktop ${LANG_ENGLISH} "A shortcut on the desktop."
LangString DescTypes ${LANG_ENGLISH} "Adds the player to the $\"Open with$\" menu and to the default apps of Windows. The programs that open your files now do not change."
!insertmacro MUI_FUNCTION_DESCRIPTION_BEGIN
  !insertmacro MUI_DESCRIPTION_TEXT ${SecPlayer} $(DescPlayer)
  !insertmacro MUI_DESCRIPTION_TEXT ${SecDesktop} $(DescDesktop)
  !insertmacro MUI_DESCRIPTION_TEXT ${SecTypes} $(DescTypes)
!insertmacro MUI_FUNCTION_DESCRIPTION_END

Function un.onInit
  StrCpy $Update 0
  ${GetParameters} $0
  ClearErrors
  ${GetOptions} $0 "/UPDATE" $1
  ${IfNot} ${Errors}
    StrCpy $Update 1
  ${EndIf}
FunctionEnd

Section "Uninstall"
  !insertmacro WaitUntilClosed "$INSTDIR"

  ; Only what was installed: the folder can have files of the user
  !include "files-uninstall.nsh"
  Delete "$SMPROGRAMS\${NAME}.lnk"
  Delete "$DESKTOP\${NAME}.lnk"

  !include "types-uninstall.nsh"
  DeleteRegKey HKCU "Software\Classes\${NAME}.Video"
  DeleteRegKey HKCU "Software\Classes\${NAME}.Audio"
  DeleteRegKey HKCU "Software\Classes\${NAME}.Playlist"
  DeleteRegKey HKCU "Software\Classes\Applications\NitPlayer.exe"
  DeleteRegValue HKCU "Software\RegisteredApplications" "${NAME}"
  DeleteRegKey HKCU "${KEY}\Capabilities"
  DeleteRegKey HKCU "${UNINSTALL_KEY}"
  DeleteRegValue HKCU "${KEY}" "InstallDir"
  DeleteRegKey /ifempty HKCU "${KEY}"

  ${If} $Update == 0
    Delete "$INSTDIR\uninstall.exe"
    RMDir "$INSTDIR"
    ${RefreshShellIcons}
    MessageBox MB_YESNO|MB_ICONQUESTION|MB_DEFBUTTON2 "Also delete your ${NAME} settings and media library? Your video and sound files are kept." /SD IDNO IDNO keep
    RMDir /r "$APPDATA\${NAME}"
    RMDir /r "$LOCALAPPDATA\${NAME}"
    keep:
  ${EndIf}
SectionEnd
