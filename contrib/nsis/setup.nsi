; Cryptographic Triangles NSIS Installer
; Produces a single setup.exe with wallet + Tor bundled
; Uses per-user install (no UAC elevation) so network drives stay visible

!include "MUI2.nsh"
!include "FileFunc.nsh"

!ifndef VERSION
  !define VERSION "0.0.0"
!endif

!define APPNAME "Cryptographic Triangles"
; Shown to the user (shortcuts, Start Menu, Add/Remove Programs, installer title).
; APPNAME stays the install-folder/registry identity so upgrades keep the same install.
!define DISPLAYNAME "Cryptographic Triangles Classic"
!define COMPANYNAME "Cryptographic Triangles"
!define EXENAME "triangles-qt.exe"

Name "${DISPLAYNAME} v${VERSION}"
OutFile "Cryptographic-Triangles-${VERSION}-win-x64-setup.exe"
InstallDir "$LOCALAPPDATA\${APPNAME}"
InstallDirRegKey HKCU "Software\${APPNAME}" "InstallDir"
RequestExecutionLevel user

; UI — icons and bitmaps are relative to THIS .nsi file
!define MUI_ICON "..\..\src\qt\res\icons\triangles.ico"
!define MUI_UNICON "..\..\src\qt\res\icons\triangles.ico"
!define MUI_HEADERIMAGE
!define MUI_HEADERIMAGE_BITMAP "..\..\share\pixmaps\nsis-header.bmp"
!define MUI_WELCOMEFINISHPAGE_BITMAP "..\..\share\pixmaps\nsis-wizard.bmp"
!define MUI_ABORTWARNING
!define MUI_FINISHPAGE_RUN "$INSTDIR\${EXENAME}"
!define MUI_FINISHPAGE_RUN_TEXT "Launch ${DISPLAYNAME}"

!insertmacro MUI_PAGE_WELCOME
!insertmacro MUI_PAGE_DIRECTORY
!insertmacro MUI_PAGE_INSTFILES
!insertmacro MUI_PAGE_FINISH

!insertmacro MUI_UNPAGE_CONFIRM
!insertmacro MUI_UNPAGE_INSTFILES

!insertmacro MUI_LANGUAGE "English"

Section "Install"
  SetOutPath "$INSTDIR"

  ; Wallet + Qt DLLs (prepared by the Package step into dist/)
  File /r "..\..\dist\*.*"

  ; Tor binary + data (prepared by Download Tor step into tor-files/)
  SetOutPath "$INSTDIR\tor"
  File /r "..\..\tor-files\*.*"

  ; Create data directory
  CreateDirectory "$APPDATA\Triangles"

  ; Uninstaller
  WriteUninstaller "$INSTDIR\uninstall.exe"

  ; Start menu — "Cryptographic Triangles Classic" so it is distinguishable from
  ; Cryptographic Triangles Tri7 wherever both wallets are installed
  CreateDirectory "$SMPROGRAMS\${DISPLAYNAME}"
  CreateShortcut "$SMPROGRAMS\${DISPLAYNAME}\${DISPLAYNAME}.lnk" "$INSTDIR\${EXENAME}" "" "$INSTDIR\${EXENAME}" 0
  CreateShortcut "$SMPROGRAMS\${DISPLAYNAME}\Uninstall.lnk" "$INSTDIR\uninstall.exe"

  ; the previous display name ("Cryptographic Triangles") is replaced, not duplicated
  Delete "$SMPROGRAMS\${APPNAME}\${APPNAME}.lnk"
  ; Both pre-branding installers shared this folder and generic Uninstall.lnk.
  ; Preserve it while the other edition has a legacy launcher.
  IfFileExists "$SMPROGRAMS\${APPNAME}\${APPNAME} Wallet.lnk" legacy_shared_done
  IfFileExists "$SMPROGRAMS\${APPNAME}\tri7d daemon.lnk" legacy_shared_done
  IfFileExists "$SMPROGRAMS\${APPNAME}\${APPNAME} node (staking).lnk" legacy_shared_done
  Delete "$SMPROGRAMS\${APPNAME}\Uninstall.lnk"
legacy_shared_done:
  RMDir "$SMPROGRAMS\${APPNAME}"
  Delete "$DESKTOP\${APPNAME}.lnk"

  ; Desktop shortcut
  CreateShortcut "$DESKTOP\${DISPLAYNAME}.lnk" "$INSTDIR\${EXENAME}" "" "$INSTDIR\${EXENAME}" 0

  ; Add/Remove Programs (per-user)
  WriteRegStr HKCU "Software\Microsoft\Windows\CurrentVersion\Uninstall\${APPNAME}" "DisplayName" "${DISPLAYNAME}"
  WriteRegStr HKCU "Software\Microsoft\Windows\CurrentVersion\Uninstall\${APPNAME}" "UninstallString" '"$INSTDIR\uninstall.exe"'
  WriteRegStr HKCU "Software\Microsoft\Windows\CurrentVersion\Uninstall\${APPNAME}" "DisplayIcon" "$INSTDIR\${EXENAME}"
  WriteRegStr HKCU "Software\Microsoft\Windows\CurrentVersion\Uninstall\${APPNAME}" "Publisher" "${COMPANYNAME}"
  WriteRegStr HKCU "Software\Microsoft\Windows\CurrentVersion\Uninstall\${APPNAME}" "DisplayVersion" "${VERSION}"
  WriteRegDWORD HKCU "Software\Microsoft\Windows\CurrentVersion\Uninstall\${APPNAME}" "NoModify" 1
  WriteRegDWORD HKCU "Software\Microsoft\Windows\CurrentVersion\Uninstall\${APPNAME}" "NoRepair" 1
  WriteRegStr HKCU "Software\${APPNAME}" "InstallDir" "$INSTDIR"

  ${GetSize} "$INSTDIR" "/S=0K" $0 $1 $2
  IntFmt $0 "0x%08X" $0
  WriteRegDWORD HKCU "Software\Microsoft\Windows\CurrentVersion\Uninstall\${APPNAME}" "EstimatedSize" "$0"
SectionEnd

Section "Uninstall"
  ; Stop running processes
  nsExec::ExecToLog 'taskkill /F /IM triangles-qt.exe'
  nsExec::ExecToLog 'taskkill /F /IM trianglesd.exe'
  nsExec::ExecToLog 'taskkill /F /IM tor.exe'

  ; Remove installation
  RMDir /r "$INSTDIR"

  ; Remove shortcuts (current display name and the previous one)
  RMDir /r "$SMPROGRAMS\${DISPLAYNAME}"
  Delete "$SMPROGRAMS\${APPNAME}\${APPNAME}.lnk"
  ; Both pre-branding installers shared this folder and generic Uninstall.lnk.
  ; Preserve it while the other edition has a legacy launcher.
  IfFileExists "$SMPROGRAMS\${APPNAME}\${APPNAME} Wallet.lnk" legacy_shared_done
  IfFileExists "$SMPROGRAMS\${APPNAME}\tri7d daemon.lnk" legacy_shared_done
  IfFileExists "$SMPROGRAMS\${APPNAME}\${APPNAME} node (staking).lnk" legacy_shared_done
  Delete "$SMPROGRAMS\${APPNAME}\Uninstall.lnk"
legacy_shared_done:
  RMDir "$SMPROGRAMS\${APPNAME}"
  Delete "$DESKTOP\${DISPLAYNAME}.lnk"
  Delete "$DESKTOP\${APPNAME}.lnk"

  ; Remove registry
  DeleteRegKey HKCU "Software\Microsoft\Windows\CurrentVersion\Uninstall\${APPNAME}"
  DeleteRegKey HKCU "Software\${APPNAME}"
SectionEnd
