; BENCtagger for Windows - installer and upgrader.
;
; Machine-wide, into Program Files, which means it asks for administrator
; rights once and installs for everyone on the box. That is the right shape
; here: BENCtagger is one executable with no per-user state, and nothing it
; writes goes near its own directory.
;
; Upgrading is the point. An installer that leaves the previous version beside
; the new one, or merges into it and leaves whatever the new build stopped
; shipping, is worse than no installer. This runs the old uninstaller first -
; after the person has clicked Install, not in .onInit, so cancelling on the
; directory page cannot leave them with nothing.
;
;   makensis -DSRCDIR=stage -DVERSION=v0.1.1 tools/windows-installer.nsi
;
; Graphics are the disk image's, in the sizes MUI fixes: assets/brand made by
; tools/make-installer-art.sh, and the same .ico the window already uses.

!include "MUI2.nsh"
!include "FileFunc.nsh"
!include "LogicLib.nsh"
!include "x64.nsh"

; File splits a path at the separator of the machine it is compiled on, and
; finds nothing when given the other kind.
!ifdef NSIS_WIN32_MAKENSIS
  !define S "\"
!else
  !define S "/"
!endif

!ifndef VERSION
  !define VERSION "dev"
!endif
!ifndef SRCDIR
  !define SRCDIR "stage"
!endif
!ifndef ICONFILE
  ; tools/windows-installer.sh passes all of these in, absolute.
  !define ICONFILE "assets/icon/benctagger.ico"
!endif
!ifndef ARTDIR
  !define ARTDIR "assets/brand"
!endif

Name "BENCtagger ${VERSION}"
!ifndef OUTFILE
  !define OUTFILE "benctagger-${VERSION}-windows-setup.exe"
!endif
; Absolute when the caller says so - makensis writes a relative OutFile beside
; the script, not into the working directory.
OutFile "${OUTFILE}"
Unicode true
RequestExecutionLevel admin

; Under a BENCO folder, not straight into Program Files. There are several of
; these now and they are one company's; a row of BENC-somethings scattered
; through Program Files reads as several unrelated things from several
; unrelated people.
;
; The uninstaller takes the BENCO folder with it only when this was the last
; one in it - see the end of the uninstall section.
InstallDir "$PROGRAMFILES64\BENCO\BENCtagger"
ShowInstDetails show
ShowUninstDetails show

; One 30 MB executable, most of which is ffmpeg. LZMA takes it to about a
; third of that; the zlib default leaves it near two thirds, on a download
; people are waiting for.
SetCompressor /SOLID lzma

; The strip along the bottom of every page. It says Nullsoft otherwise, which
; is true and is not the name anyone is looking for there.
BrandingText "BENCO Holdings - MIT licensed"

!define REGKEY "Software\Microsoft\Windows\CurrentVersion\Uninstall\BENCtagger"

; Four numbers or the compiler refuses it, so the workflow passes this in
; alongside the display version. Without it the setup .exe has no version at
; all in its properties, which is the one place a person checks when they have
; two of them in Downloads and no idea which is newer.
!ifndef VIVERSION
  !define VIVERSION "0.0.0.0"
!endif
VIProductVersion "${VIVERSION}"
VIAddVersionKey "ProductName"     "BENCtagger"
VIAddVersionKey "ProductVersion"  "${VERSION}"
VIAddVersionKey "FileVersion"     "${VIVERSION}"
VIAddVersionKey "FileDescription" "BENCtagger audio tag editor - setup"
VIAddVersionKey "CompanyName"     "BENCO Holdings"
VIAddVersionKey "LegalCopyright"  "MIT licensed; contains LGPL libraries - see NOTICE"

; ---------------------------------------------------------------- interface

!define MUI_ABORTWARNING
; The description under the list instead of beside it, where it leaves the
; list too narrow for its own names.
!define MUI_COMPONENTSPAGE_SMALLDESC
!define MUI_ICON   "${ICONFILE}"
!define MUI_UNICON "${ICONFILE}"

!define MUI_HEADERIMAGE
!define MUI_HEADERIMAGE_BITMAP "${ARTDIR}${S}nsis-header.bmp"
!define MUI_HEADERIMAGE_RIGHT
!define MUI_WELCOMEFINISHPAGE_BITMAP "${ARTDIR}${S}nsis-welcome.bmp"

; MUI_BGCOLOR is deliberately left alone. It would paint the header strip and
; the welcome page in the phosphor near-black, which is the look - and leave
; MUI's own header text black on top of it, which is not readable. The art is
; dark tiles on MUI's white; that part is by design.

!define MUI_WELCOMEPAGE_TITLE "BENCtagger ${VERSION}"
!define MUI_WELCOMEPAGE_TEXT "Titles, artists and a cover, on any song. Drop one in, fill in the blanks, save.$\r$\n$\r$\nThis installs BENCtagger into Program Files\BENCO for everyone who uses this computer. There is nothing else to install.$\r$\n$\r$\nAn existing BENCtagger is replaced, not installed beside."

!define MUI_FINISHPAGE_RUN
!define MUI_FINISHPAGE_RUN_TEXT "Run BENCtagger"
!define MUI_FINISHPAGE_RUN_FUNCTION LaunchUnelevated

; A link rather than MUI_FINISHPAGE_SHOWREADME, which would hand README.md to
; the shell - and a stock Windows has nothing registered for .md, so the last
; thing a successful install would do is ask which program to open it with.
!define MUI_FINISHPAGE_LINK "github.com/bropple/BENCtagger"
!define MUI_FINISHPAGE_LINK_LOCATION "https://github.com/bropple/BENCtagger"

!insertmacro MUI_PAGE_WELCOME
!insertmacro MUI_PAGE_LICENSE "${SRCDIR}${S}LICENSE"
!insertmacro MUI_PAGE_COMPONENTS
!insertmacro MUI_PAGE_DIRECTORY
!insertmacro MUI_PAGE_INSTFILES
!insertmacro MUI_PAGE_FINISH
!insertmacro MUI_UNPAGE_CONFIRM
!insertmacro MUI_UNPAGE_INSTFILES
!insertmacro MUI_LANGUAGE "English"

Var PrevUninst      ; the old version's uninstaller, "" if this is a fresh box
Var PrevDir
Var PrevVersion
Var WorkDir         ; what the shortcuts start in - see the comment in .onInit

; The installer runs elevated, so anything it starts is elevated too, and a
; program launched that way writes files nobody can then edit - which here
; means every song it saves lands owned by Administrator. Handing the
; path to Explorer, which is running as the person at the keyboard, starts it
; as them. It is a trick, but it is the one that works without a plugin.
Function LaunchUnelevated
  Exec '"$WINDIR\explorer.exe" "$INSTDIR\benctagger.exe"'
FunctionEnd

Function .onInit
  ; A 32-bit installer sees a redirected registry and a redirected Program
  ; Files unless it says otherwise. Everything below - including the entry
  ; Apps & Features reads - belongs in the 64-bit view, because the program
  ; being installed is 64-bit.
  ${IfNot} ${RunningX64}
    MessageBox MB_ICONSTOP \
      "BENCtagger is built for 64-bit Windows and this is a 32-bit system."
    Abort
  ${EndIf}
  SetRegView 64
  SetShellVarContext all      ; Start Menu and Desktop for every user

  ; The shortcuts start in the person's Music folder rather than in Program
  ; Files. Nothing about opening a file cares, but the file dialogs open
  ; wherever the program started, and that has to be a folder they can write
  ; to. Program Files is not, and Music is where the songs are.
  ;
  ; "current" while reading it, because with the context still set to all this
  ; is the Public folder. Under an over-the-shoulder UAC prompt this resolves
  ; to the administrator whose password was typed rather than to the person
  ; using the machine; there is no way to ask NSIS for the latter, and the
  ; dialog simply opens somewhere else if that folder is not theirs.
  SetShellVarContext current
  StrCpy $WorkDir "$MUSIC"
  ${If} $WorkDir == ""
    StrCpy $WorkDir "$DOCUMENTS"
  ${EndIf}
  SetShellVarContext all
  ${If} $WorkDir == ""
    StrCpy $WorkDir "$INSTDIR"
  ${EndIf}

  ; Find whatever is already installed, and install over the top of it rather
  ; than into the default directory - someone who moved it to D: meant it.
  ReadRegStr $PrevUninst   HKLM "${REGKEY}" "UninstallString"
  ReadRegStr $PrevDir      HKLM "${REGKEY}" "InstallLocation"
  ReadRegStr $PrevVersion  HKLM "${REGKEY}" "DisplayVersion"
  ${If} $PrevUninst != ""
    ; Written quoted, read back quoted. ExecWait wants it that way and
    ; ${GetParent} does not.
    StrCpy $0 $PrevUninst 1
    ${If} $0 == '"'
      StrLen $1 $PrevUninst
      IntOp $1 $1 - 2
      StrCpy $PrevUninst $PrevUninst $1 1
    ${EndIf}
    ${If} $PrevDir == ""
      ${GetParent} "$PrevUninst" $PrevDir
    ${EndIf}
    ${If} $PrevDir != ""
      StrCpy $INSTDIR "$PrevDir"
    ${EndIf}
  ${EndIf}
FunctionEnd

; ---------------------------------------------------------------- upgrade
;
; Runs after the components and directory pages, so a person who gets this far
; and then cancels still has the version they started with.

Section -Upgrade
  ; $PrevDir has to be non-empty as well: it is the value of _?=, and an empty
  ; one turns a silent uninstall into a syntax error the person never sees.
  ${If} $PrevUninst != ""
  ${AndIf} $PrevDir != ""
  ${AndIf} ${FileExists} "$PrevUninst"
    DetailPrint "Removing BENCtagger $PrevVersion"
    ; _?= keeps the uninstaller where it is instead of copying itself to a
    ; temporary directory and returning immediately - without it ExecWait does
    ; not wait, and the removal races the installation that follows.
    ExecWait '"$PrevUninst" /S _?=$PrevDir' $0
    DetailPrint "  uninstaller returned $0"
    Delete "$PrevUninst"    ; _?= means it cannot delete itself
  ${EndIf}
SectionEnd

; ---------------------------------------------------------------- program

Section "BENCtagger (the program)" SEC_APP
  SectionIn RO
  SetOutPath "$INSTDIR"
  SetOverwrite on

  ; One executable. It carries its font, its icon, every licence text and its
  ; own ffmpeg inside itself, so there is no folder of libraries beside it and
  ; no way for it to stop working because a file went missing.
  File "${SRCDIR}${S}benctagger.exe"
  File "${SRCDIR}${S}README.md"
  File "${SRCDIR}${S}ARCHITECTURE.md"
  File "${SRCDIR}${S}LICENSE"
  File "${SRCDIR}${S}NOTICE"
  File "${SRCDIR}${S}BINARY-LICENCE.txt"
  File /nonfatal "${SRCDIR}${S}ffmpeg-configure.txt"

  ; The Start Menu entry starts in Music; the uninstaller starts where it
  ; lives. NSIS takes a shortcut's working directory from the last SetOutPath.
  CreateDirectory "$SMPROGRAMS\BENCtagger"
  SetOutPath "$WorkDir"
  CreateShortCut "$SMPROGRAMS\BENCtagger\BENCtagger.lnk" \
                 "$INSTDIR\benctagger.exe" "" "$INSTDIR\benctagger.exe" 0
  SetOutPath "$INSTDIR"
  CreateShortCut "$SMPROGRAMS\BENCtagger\Uninstall BENCtagger.lnk" \
                 "$INSTDIR\uninstall.exe"
SectionEnd

Section "Desktop shortcut" SEC_DESKTOP
  SetOutPath "$WorkDir"
  CreateShortCut "$DESKTOP\BENCtagger.lnk" \
                 "$INSTDIR\benctagger.exe" "" "$INSTDIR\benctagger.exe" 0
  SetOutPath "$INSTDIR"
SectionEnd

; ------------------------------------------------------------- right-click menu
;
; On the menu, not in charge. Somebody who installs a tag editor has not asked
; for every song on their machine to stop playing when it is double-clicked.
;
; Three registrations, because Windows has three places to look:
;   OpenWithProgids         the Open with menu itself
;   Applications            the longer "Choose another app" list. On its own it
;                           does not reach the menu, which is how v0.1.0 shipped
;   SystemFileAssociations  "Edit tags with BENCtagger" on the menu directly;
;                           Windows 11 keeps those under Show more options

!define CLASSES  "Software\Classes"
!define OPENWITH "${CLASSES}\Applications\benctagger.exe"
!define PROGID   "BENCtagger.Song"

!macro EachSong DO
  !insertmacro ${DO} "mp3"
  !insertmacro ${DO} "m4a"
  !insertmacro ${DO} "m4b"
  !insertmacro ${DO} "mp4"
  !insertmacro ${DO} "aac"
  !insertmacro ${DO} "flac"
  !insertmacro ${DO} "ogg"
  !insertmacro ${DO} "oga"
  !insertmacro ${DO} "opus"
  !insertmacro ${DO} "wav"
  !insertmacro ${DO} "aif"
  !insertmacro ${DO} "aiff"
  !insertmacro ${DO} "wma"
  !insertmacro ${DO} "wv"
  !insertmacro ${DO} "ape"
  !insertmacro ${DO} "mpc"
  !insertmacro ${DO} "tta"
  !insertmacro ${DO} "dsf"
  !insertmacro ${DO} "mka"
  !insertmacro ${DO} "ac3"
  !insertmacro ${DO} "au"
!macroend

; NeverDefault: for a type nothing else has claimed, the only verb there is
; would otherwise become the double-click. Single: one file at a time, so it is
; not offered for a selection of twenty.
!macro MenuAdd EXT
  WriteRegStr HKLM "${OPENWITH}\SupportedTypes" ".${EXT}" ""
  WriteRegStr HKLM "${CLASSES}\.${EXT}\OpenWithProgids" "${PROGID}" ""
  !define VERB "${CLASSES}\SystemFileAssociations\.${EXT}\shell\BENCtagger"
  WriteRegStr HKLM "${VERB}" "" "Edit tags with BENCtagger"
  WriteRegStr HKLM "${VERB}" "Icon" '"$INSTDIR\benctagger.exe",0'
  WriteRegStr HKLM "${VERB}" "MultiSelectModel" "Single"
  WriteRegStr HKLM "${VERB}" "NeverDefault" ""
  WriteRegStr HKLM "${VERB}\command" "" '"$INSTDIR\benctagger.exe" "%1"'
  !undef VERB
!macroend

; Only what is ours: other programs keep values in the same OpenWithProgids.
!macro MenuRemove EXT
  DeleteRegValue HKLM "${CLASSES}\.${EXT}\OpenWithProgids" "${PROGID}"
  DeleteRegKey HKLM "${CLASSES}\SystemFileAssociations\.${EXT}\shell\BENCtagger"
!macroend

Section "Add to the right-click menu" SEC_ASSOC
  WriteRegStr HKLM "${OPENWITH}" "FriendlyAppName" "BENCtagger"
  WriteRegStr HKLM "${OPENWITH}\shell\open\command" \
                   "" '"$INSTDIR\benctagger.exe" "%1"'
  WriteRegStr HKLM "${CLASSES}\${PROGID}" "" "Song"
  WriteRegStr HKLM "${CLASSES}\${PROGID}\DefaultIcon" "" '"$INSTDIR\benctagger.exe",0'
  WriteRegStr HKLM "${CLASSES}\${PROGID}\shell\open" "FriendlyAppName" "BENCtagger"
  WriteRegStr HKLM "${CLASSES}\${PROGID}\shell\open\command" \
                   "" '"$INSTDIR\benctagger.exe" "%1"'
  !insertmacro EachSong MenuAdd

  ; Without this Explorer does not notice until it is restarted.
  System::Call 'shell32::SHChangeNotify(i 0x8000000, i 0, i 0, i 0)'
SectionEnd

!insertmacro MUI_FUNCTION_DESCRIPTION_BEGIN
  !insertmacro MUI_DESCRIPTION_TEXT ${SEC_APP} \
    "The program itself. One executable."
  !insertmacro MUI_DESCRIPTION_TEXT ${SEC_DESKTOP} \
    "A shortcut on the desktop as well as in the Start Menu."
  !insertmacro MUI_DESCRIPTION_TEXT ${SEC_ASSOC} \
    "Right-click a song to edit its tags. What a double-click does is left alone."
!insertmacro MUI_FUNCTION_DESCRIPTION_END

; ---------------------------------------------------------------- post

Section -Post
  WriteUninstaller "$INSTDIR\uninstall.exe"
  WriteRegStr   HKLM "${REGKEY}" "DisplayName"     "BENCtagger"
  WriteRegStr   HKLM "${REGKEY}" "DisplayVersion"  "${VERSION}"
  WriteRegStr   HKLM "${REGKEY}" "Publisher"       "BENCO Holdings"
  WriteRegStr   HKLM "${REGKEY}" "URLInfoAbout"    "https://github.com/bropple/BENCtagger"
  WriteRegStr   HKLM "${REGKEY}" "DisplayIcon"     "$INSTDIR\benctagger.exe"
  WriteRegStr   HKLM "${REGKEY}" "UninstallString" "$\"$INSTDIR\uninstall.exe$\""
  WriteRegStr   HKLM "${REGKEY}" "QuietUninstallString" \
                                                   "$\"$INSTDIR\uninstall.exe$\" /S"
  WriteRegStr   HKLM "${REGKEY}" "InstallLocation" "$INSTDIR"
  WriteRegDWORD HKLM "${REGKEY}" "NoModify" 1
  WriteRegDWORD HKLM "${REGKEY}" "NoRepair" 1
  ${GetSize} "$INSTDIR" "/S=0K" $0 $1 $2
  IntFmt $0 "0x%08X" $0
  WriteRegDWORD HKLM "${REGKEY}" "EstimatedSize" "$0"
SectionEnd

; ---------------------------------------------------------------- uninstall

Function un.onInit
  SetRegView 64
  SetShellVarContext all
FunctionEnd

Section "Uninstall"
  Delete "$INSTDIR\benctagger.exe"
  Delete "$INSTDIR\README.md"
  Delete "$INSTDIR\ARCHITECTURE.md"
  Delete "$INSTDIR\LICENSE"
  Delete "$INSTDIR\NOTICE"
  Delete "$INSTDIR\BINARY-LICENCE.txt"
  Delete "$INSTDIR\ffmpeg-configure.txt"
  Delete "$INSTDIR\uninstall.exe"

  ; By name, not RMDir /r: a song somebody saved into the install directory
  ; is theirs, and the plain RMDir leaves the folder exactly when there is
  ; something in it worth leaving.
  RMDir "$INSTDIR"

  ; And the BENCO folder above it, when this went to the default place.
  ;
  ; RMDir without /r removes a directory only when it is empty, so BENCO goes
  ; when this was the last BENC program in it and stays when another is still
  ; installed beside it. RMDir /r there would uninstall the neighbours.
  ;
  ; Only for the default directory. Setup lets the directory be changed, and
  ; what sits above a path somebody typed themselves is not this uninstaller's
  ; to remove - an install into D:\Apps\BENCtagger should not take D:\Apps with
  ; it on the way out, however empty it happens to be.
  StrCmp $INSTDIR "$PROGRAMFILES64\BENCO\BENCtagger" 0 +2
    RMDir "$INSTDIR\.."

  Delete "$SMPROGRAMS\BENCtagger\BENCtagger.lnk"
  Delete "$SMPROGRAMS\BENCtagger\Uninstall BENCtagger.lnk"
  RMDir  "$SMPROGRAMS\BENCtagger"
  Delete "$DESKTOP\BENCtagger.lnk"

  !insertmacro EachSong MenuRemove
  DeleteRegKey HKLM "${CLASSES}\${PROGID}"
  DeleteRegKey HKLM "${OPENWITH}"
  System::Call 'shell32::SHChangeNotify(i 0x8000000, i 0, i 0, i 0)'

  DeleteRegKey HKLM "${REGKEY}"
SectionEnd
