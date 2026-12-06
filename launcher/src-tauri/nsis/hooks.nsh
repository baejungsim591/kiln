; Kiln Launcher installer hooks (tauri.conf.json bundle.windows.nsis.installerHooks).
;
; "Come back after installing Kiln" (Crucible, DESIGN 1.3): a download from a pack page's "Get Kiln" is named
; ...-setup.crucible-<CODE>.exe. The installer leaves its own file name beside the launcher; the launcher reads that note
; once at its next start (kiln_manage::crucible::links::RESUME_FILE), removes it and opens that pack's preview. Every
; install writes the note; an ordinary file name (or the updater's) carries no code and is simply removed.
;
; .kiln and .kilnpack files: Tauri's installer associates them (bundle.fileAssociations: the ProgIDs are the
; associations' names, "Kiln Mod" and "Crucible Modpack"; the open command `"<launcher>" "%1"`) but gives them the
; launcher exe's own icon and never tells Explorer, which kept showing them as bare files until it rebuilt its icon
; cache. Here each type gets its own icon (branding/filetypes, installed beside the launcher), the extension lists its
; ProgID under OpenWithProgids, and Explorer is told the associations changed (SHChangeNotify SHCNE_ASSOCCHANGED). The
; keys are SHCTX: HKCU for this per-user installer, HKLM if it is ever made per-machine. A program the player chose
; for these files in Windows (UserChoice) stays theirs: nothing here touches it.

; this file's folder, now: a macro's ${__FILEDIR__} would be the generated installer.nsi's
!define KILN_FILETYPE_ICONS "${__FILEDIR__}/../icons/filetypes"
!define KILN_MOD_PROGID "Kiln Mod"
!define KILN_PACK_PROGID "Crucible Modpack"

!macro KILN_ASSOC_CHANGED
  ; SHCNE_ASSOCCHANGED, SHCNF_FLUSH (returns once Explorer has taken it)
  System::Call 'shell32::SHChangeNotify(i 0x08000000, i 0x1000, p 0, p 0)'
!macroend

!macro NSIS_HOOK_POSTINSTALL
  ClearErrors
  FileOpen $0 "$INSTDIR\crucible-resume.txt" w
  IfErrors +3
  FileWrite $0 "$EXEFILE"
  FileClose $0

  SetOutPath "$INSTDIR\filetypes"
  File "${KILN_FILETYPE_ICONS}/kiln-mod.ico"
  File "${KILN_FILETYPE_ICONS}/kiln-pack.ico"
  SetOutPath "$INSTDIR"
  WriteRegStr SHCTX "Software\Classes\${KILN_MOD_PROGID}\DefaultIcon" "" "$\"$INSTDIR\filetypes\kiln-mod.ico$\",0"
  WriteRegStr SHCTX "Software\Classes\${KILN_PACK_PROGID}\DefaultIcon" "" "$\"$INSTDIR\filetypes\kiln-pack.ico$\",0"
  WriteRegStr SHCTX "Software\Classes\.kiln\OpenWithProgids" "${KILN_MOD_PROGID}" ""
  WriteRegStr SHCTX "Software\Classes\.kilnpack\OpenWithProgids" "${KILN_PACK_PROGID}" ""
  WriteRegStr SHCTX "Software\Classes\.kiln" "Content Type" "application/vnd.kiln.mod+zip"
  WriteRegStr SHCTX "Software\Classes\.kilnpack" "Content Type" "application/vnd.kiln.pack+zip"
  !insertmacro KILN_ASSOC_CHANGED
!macroend

!macro NSIS_HOOK_PREUNINSTALL
  Delete "$INSTDIR\crucible-resume.txt"
!macroend

; after Tauri's uninstall (which also deletes the ProgIDs, APP_UNASSOCIATE), so a stopped uninstall (the launcher still
; running) leaves the icons in place; the install folder, empty now, goes too
!macro NSIS_HOOK_POSTUNINSTALL
  Delete "$INSTDIR\filetypes\kiln-mod.ico"
  Delete "$INSTDIR\filetypes\kiln-pack.ico"
  RMDir "$INSTDIR\filetypes"
  RMDir "$INSTDIR"
  DeleteRegValue SHCTX "Software\Classes\.kiln\OpenWithProgids" "${KILN_MOD_PROGID}"
  DeleteRegKey /ifempty SHCTX "Software\Classes\.kiln\OpenWithProgids"
  DeleteRegValue SHCTX "Software\Classes\.kilnpack\OpenWithProgids" "${KILN_PACK_PROGID}"
  DeleteRegKey /ifempty SHCTX "Software\Classes\.kilnpack\OpenWithProgids"
  DeleteRegValue SHCTX "Software\Classes\.kiln" "Content Type"
  DeleteRegValue SHCTX "Software\Classes\.kilnpack" "Content Type"
  !insertmacro KILN_ASSOC_CHANGED
!macroend
