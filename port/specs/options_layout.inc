// The Options dialog as upstream's OptionsDialog.cpp lays it out
// (zpf_options_layout_row): kind, id, name, label, key, type, value, least,
// group. Its pages in upstream's order, each with its controls in the page's
// order (the *Page2.rc files), without Windows' own.
// The System page: its list is the desktop's (zpf_desktop_rows); after the
// values, Apply sets the associations (value 1).
{"page", "IDD_SYSTEM", "", ZPF_TEXT("System"), "", 0, 1, 0, 0},
// The 7-Zip page, without the 32-bit menu and Zone.Id; after the values,
// Apply writes the shell menu where the platform writes it then (value 1).
{"page", "IDD_MENU", "", ZPF_TEXT("7-Zip"), "", 0, 1, 0, 0},
{"shell", "IDX_SYSTEM_INTEGRATE_TO_MENU", "ShellOption0", ZPF_TEXT("Integrate 7-Zip to shell context menu"), "", 0, 0, 0, 0},
{"check", "IDX_SYSTEM_CASCADED_MENU", "ShellOption2", ZPF_TEXT("Cascaded context menu"), "Options/CascadedMenu", ZPFM_SETTING_BOOL, 0, 0, 0},
{"check", "IDX_SYSTEM_ICON_IN_MENU", "ShellOption3", ZPF_TEXT("Icons in context menu"), "Options/MenuIcons", ZPFM_SETTING_BOOL, 0, 0, 0},
{"check", "IDX_EXTRACT_ELIM_DUP", "ShellOption4", ZPF_TEXT("Eliminate duplication of root folder"), "Options/ElimDupExtract", ZPFM_SETTING_BOOL, 0, 0, 0},
{"list", "IDL_SYSTEM_OPTIONS", "ShellItems", ZPF_TEXT("Context menu items:"), "Options/ContextMenu", ZPFM_SETTING_U32, 0, 0, 0},
// The Folders page: the working folder's three saved together (group 1), as
// upstream's OnApply; then 7zpfm's Trash.
{"page", "IDD_FOLDERS", "", ZPF_TEXT("Folders"), "", 0, 0, 0, 0},
{"text", "IDT_FOLDERS_WORKING_FOLDER", "", ZPF_TEXT("Working folder"), "", 0, 0, 0, 0},
{"radio", "IDR_FOLDERS_WORK_SYSTEM", "WorkMode0", ZPF_TEXT("System temp folder"), "Options/WorkDirType", ZPFM_SETTING_U32, 0, 0, 1},
{"radio", "IDR_FOLDERS_WORK_CURRENT", "WorkMode1", ZPF_TEXT("Current"), "Options/WorkDirType", ZPFM_SETTING_U32, 1, 0, 1},
{"radio", "IDR_FOLDERS_WORK_SPECIFIED", "WorkMode2", ZPF_TEXT("Specified:"), "Options/WorkDirType", ZPFM_SETTING_U32, 2, 0, 1},
{"path", "IDE_FOLDERS_WORK_PATH", "WorkDirPath", "", "Options/WorkDirPath", ZPFM_SETTING_STRING, 2, 0, 1},
{"check", "IDX_FOLDERS_WORK_FOR_REMOVABLE", "TempRemovableOnly", ZPF_TEXT("Use for removable drives only"), "Options/TempRemovableOnly", ZPFM_SETTING_BOOL, 0, 0, 1},
{"check", "ZPF_FOLDERS_USE_TRASH", "UseTrash", ZPF_TEXT("Move deleted files to Trash"), "Options/UseTrash", ZPFM_SETTING_BOOL, 0, 0, 0},
// The Editor page: each command with its "..." (zpf_command_browse_start).
{"page", "IDD_EDIT", "", ZPF_TEXT("Editor"), "", 0, 0, 0, 0},
{"program", "IDE_EDIT_VIEWER", "FM/Viewer", ZPF_TEXT("View:"), "FM/Viewer", ZPFM_SETTING_STRING, 0, 0, 0},
{"program", "IDE_EDIT_EDITOR", "FM/Editor", ZPF_TEXT("Editor:"), "FM/Editor", ZPFM_SETTING_STRING, 0, 0, 0},
{"program", "IDE_EDIT_DIFF", "FM/Diff", ZPF_TEXT("Diff:"), "FM/Diff", ZPFM_SETTING_STRING, 0, 0, 0},
// The Settings page, without the system menu; large pages where the engine
// has them (not macOS); 7zpfm's drag mode; the dictionary limit, its check
// box upstream's colon (MY_CONTROL_CHECKBOX_COLON).
{"page", "IDD_SETTINGS", "", ZPF_TEXT("Settings"), "", 0, 0, 0, 0},
{"check", "IDX_SETTINGS_SHOW_DOTS", "FM/ShowDots", ZPF_TEXT("Show \"..\" item"), "FM/ShowDots", ZPFM_SETTING_BOOL, 0, 0, 0},
{"check", "IDX_SETTINGS_SHOW_REAL_FILE_ICONS", "FM/ShowRealFileIcons", ZPF_TEXT("Show real file icons"), "FM/ShowRealFileIcons", ZPFM_SETTING_BOOL, 0, 0, 0},
{"check", "IDX_SETTINGS_FULL_ROW", "FM/FullRow", ZPF_TEXT("Full row select"), "FM/FullRow", ZPFM_SETTING_BOOL, 0, 0, 0},
{"check", "IDX_SETTINGS_SHOW_GRID", "FM/ShowGrid", ZPF_TEXT("Show grid lines"), "FM/ShowGrid", ZPFM_SETTING_BOOL, 0, 0, 0},
{"check", "IDX_SETTINGS_SINGLE_CLICK", "FM/SingleClick", ZPF_TEXT("Single-click to open an item"), "FM/SingleClick", ZPFM_SETTING_BOOL, 0, 0, 0},
{"check", "IDX_SETTINGS_ALTERNATIVE_SELECTION", "FM/AlternativeSelection", ZPF_TEXT("Alternative selection mode"), "FM/AlternativeSelection", ZPFM_SETTING_BOOL, 0, 0, 0},
#ifndef __APPLE__
{"check", "IDX_SETTINGS_LARGE_PAGES", "LargePages", ZPF_TEXT("Use large memory pages"), "LargePages", ZPFM_SETTING_BOOL, 0, 0, 0},
#endif
{"check", "ZPF_SETTINGS_DRAG_COMPATIBILITY", "ArchiveDragCompatibility", ZPF_TEXT("Extract archive files before dragging (compatibility mode)"), "FM/ArchiveDragCompatibility", ZPFM_SETTING_BOOL, 0, 0, 0},
{"text", "IDT_MEM_USAGE_EXTRACT", "", ZPF_TEXT("Maximum amount of RAM memory usage allowed to unpack archives:"), "", 0, 0, 0, 0},
{"limit", "IDX_SETTINGS_MEM_SET", "MemLimitEnabled", ":", "Extraction/MemLimit", ZPFM_SETTING_U32, 4, 1, 0},
// The Language page (LangPage.cpp): the core's list (zpf_language_list_open).
{"page", "IDD_LANG", "", ZPF_TEXT("Language"), "", 0, 0, 0, 0},
{"language", "IDC_LANG_LANG", "Language", ZPF_TEXT("Language:"), "Lang", ZPFM_SETTING_STRING, 0, 0, 0},
