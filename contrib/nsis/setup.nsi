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

Var StageOnly
Var StageDirectory

; A future authenticated update coordinator can ask this signed setup
; package to extract into a fresh nonce-derived temporary directory only.
; It must still verify metadata, wait for clean shutdown, validate staged
; files and perform the reviewed journaled swap. This is not installation.
Function .onInit
  StrCpy $StageOnly "0"
  ${GetParameters} $0
  ClearErrors
  ${GetOptions} $0 "/TRI_STAGE_ONLY" $1
  IfErrors regular_install
  ; Recognized stage switch must obey one exact silent command contract.
  ; No /D or other caller-controlled path; malformed stage requests never
  ; fall back to a normal install.
  IfSilent stage_parse stage_invalid
stage_parse:
  StrCpy $2 $0 19
  StrCmpS $2 "/S /TRI_STAGE_ONLY=" 0 stage_invalid
  StrCpy $1 $0 "" 19
  StrLen $2 $1
  IntCmp $2 64 stage_nonce_start stage_invalid stage_invalid
stage_nonce_start:
  StrCpy $3 0
stage_next:
  IntCmp $3 64 stage_create stage_char stage_invalid
stage_char:
  StrCpy $4 $1 1 $3
  StrCpy $5 0
stage_hex_next:
  IntCmp $5 16 stage_invalid stage_hex_char stage_invalid
stage_hex_char:
  StrCpy $6 "0123456789abcdef" 1 $5
  StrCmpS $4 $6 stage_hex_ok
  IntOp $5 $5 + 1
  Goto stage_hex_next
stage_hex_ok:
  IntOp $3 $3 + 1
  Goto stage_next
stage_create:
  StrCpy $StageDirectory "$TEMP\TRI-Classic-Stage-$1"
  ; Never set the installer destination to a pre-existing stage. Refuse
  ; known collisions before loading the System plug-in; the atomic create
  ; below still covers races and a pre-existing non-directory object.
  IfFileExists "$StageDirectory\*" stage_invalid
  IfFileExists "$StageDirectory" stage_invalid
  ; CreateDirectoryW atomically refuses an existing destination. Do not
  ; delete/reuse a previous stage even if a nonce was repeated.
  System::Call 'kernel32::CreateDirectoryW(w "$StageDirectory", p 0) i.r0'
  StrCmp $0 0 stage_invalid
  StrCpy $INSTDIR $StageDirectory
  StrCpy $StageOnly "1"
  ClearErrors
  Return
stage_invalid:
  SetErrorLevel 10
  Quit
regular_install:
  ClearErrors
FunctionEnd

Section "Install"
  ClearErrors
  SetOutPath "$INSTDIR"

  ; Wallet + Qt DLLs (prepared by the Package step into dist/)
  File /r "..\..\dist\*.*"
  IfErrors 0 wallet_payload_done
  StrCmp $StageOnly "1" stage_payload_failed
wallet_payload_done:

  ; Tor binary + data (prepared by Download Tor step into tor-files/)
  SetOutPath "$INSTDIR\tor"
  File /r "..\..\tor-files\*.*"
  IfErrors 0 tor_payload_done
  StrCmp $StageOnly "1" stage_payload_failed
tor_payload_done:
  StrCmp $StageOnly "1" stage_payload_finish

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
  Goto install_done

stage_payload_finish:
  ; Extraction mode never writes registry, shortcuts, or wallet data; no
  ; installer UI or application relaunch. The uninstaller itself is merely
  ; a staged application file, not executed.
  ClearErrors
  WriteUninstaller "$INSTDIR\uninstall.exe"
  IfErrors stage_payload_failed
  SetErrorLevel 0
  Goto install_done
stage_payload_failed:
  ; Preserve partial stage for caller to diagnose; never delete old app data.
  SetErrorLevel 11
  Abort
install_done:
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
