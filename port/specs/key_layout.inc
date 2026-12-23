// Every command's key (zpf_key_layout_row): key, macOS's key, symbol, flags,
// the modifiers it may be held with too, on Linux and on macOS.
// The menu's hints, in IDM_MENU's order (the key as the hint writes it):
// Enter: as Qt and Swift took it before the table, upstream's being its list
// view's activation.
{"Enter", "Enter", "IDM_OPEN", ZPF_KEY_ROW_MENU | ZPF_KEY_ROW_MAC_MENU, "Shift+Ctrl+Alt", ""},
{"Ctrl+PgDn", "Control+PgDn", "IDM_OPEN_INSIDE", ZPF_KEY_ROW_MENU | ZPF_KEY_ROW_MAC_MENU, "", ""},
{"Shift+Enter", "Shift+Enter", "IDM_OPEN_OUTSIDE", ZPF_KEY_ROW_MENU | ZPF_KEY_ROW_MAC_MENU, "", ""},
{"F3", "F3", "IDM_FILE_VIEW", ZPF_KEY_ROW_MENU | ZPF_KEY_ROW_MAC_MENU, "", ""},
{"F4", "F4", "IDM_FILE_EDIT", ZPF_KEY_ROW_MENU | ZPF_KEY_ROW_MAC_MENU, "", ""},
{"F2", "F2", "IDM_RENAME", ZPF_KEY_ROW_MENU | ZPF_KEY_ROW_MAC_MENU | ZPF_KEY_ROW_REFUSAL, "", ""},
{"F5", "F5", "IDM_COPY_TO", ZPF_KEY_ROW_MENU | ZPF_KEY_ROW_MAC_MENU, "", ""},
{"F6", "F6", "IDM_MOVE_TO", ZPF_KEY_ROW_MENU | ZPF_KEY_ROW_MAC_MENU | ZPF_KEY_ROW_REFUSAL, "", ""},
{"Del", "Del", "IDM_DELETE", ZPF_KEY_ROW_MENU | ZPF_KEY_ROW_MAC_MENU | ZPF_KEY_ROW_REFUSAL, "Ctrl+Alt", ""},
{"Alt+Enter", "Alt+Enter", "IDM_PROPERTIES", ZPF_KEY_ROW_MENU | ZPF_KEY_ROW_MAC_MENU, "", ""},
// macOS keeps Command+Z for Undo.
{"Ctrl+Z", "Control+Z", "IDM_COMMENT", ZPF_KEY_ROW_MENU | ZPF_KEY_ROW_MAC_MENU | ZPF_KEY_ROW_REFUSAL, "Shift+Alt", ""},
{"F7", "F7", "IDM_CREATE_FOLDER", ZPF_KEY_ROW_MENU | ZPF_KEY_ROW_MAC_MENU | ZPF_KEY_ROW_REFUSAL, "", ""},
{"Ctrl+N", "Ctrl+N", "IDM_CREATE_FILE", ZPF_KEY_ROW_MENU | ZPF_KEY_ROW_MAC_MENU | ZPF_KEY_ROW_REFUSAL, "Shift+Alt", ""},
// macOS's Quit is the application menu's.
{"Alt+F4", "", "IDCLOSE", ZPF_KEY_ROW_MENU | ZPF_KEY_ROW_PATH_BOX, "", ""},
// The Grey keys are the numpad's; on macOS + - and * are the main keyboard's
// too (DIVERGENCES.md).
{"Shift+[Grey +]", "Shift+[Grey +]", "IDM_SELECT_ALL", ZPF_KEY_ROW_MENU, "Ctrl", ""},
{"Shift+[Grey -]", "Shift+[Grey -]", "IDM_DESELECT_ALL", ZPF_KEY_ROW_MENU, "Ctrl", ""},
{"Grey *", "*", "IDM_INVERT_SELECTION", ZPF_KEY_ROW_MENU | ZPF_KEY_ROW_MAC_MENU, "Shift+Ctrl+Alt", "Shift+Ctrl+Alt+Control"},
{"Grey +", "+", "IDM_SELECT", ZPF_KEY_ROW_MENU | ZPF_KEY_ROW_MAC_MENU, "", ""},
{"Grey -", "-", "IDM_DESELECT", ZPF_KEY_ROW_MENU | ZPF_KEY_ROW_MAC_MENU, "Ctrl", ""},
{"Alt+[Grey+]", "Alt++", "IDM_SELECT_BY_TYPE", ZPF_KEY_ROW_MENU | ZPF_KEY_ROW_MAC_MENU, "Shift+Ctrl", ""},
{"Alt+[Grey -]", "Alt+-", "IDM_DESELECT_BY_TYPE", ZPF_KEY_ROW_MENU | ZPF_KEY_ROW_MAC_MENU, "Shift+Ctrl", ""},
// Ctrl with a digit: Shift too, not Alt, which with a digit is a
// bookmark's key (PanelKey.cpp tests rightCtrl || alt first).
{"Ctrl+1", "Ctrl+1", "IDM_VIEW_LARGE_ICONS", ZPF_KEY_ROW_MENU | ZPF_KEY_ROW_MAC_MENU, "Shift", ""},
{"Ctrl+2", "Ctrl+2", "IDM_VIEW_SMALL_ICONS", ZPF_KEY_ROW_MENU | ZPF_KEY_ROW_MAC_MENU, "Shift", ""},
{"Ctrl+3", "Ctrl+3", "IDM_VIEW_LIST", ZPF_KEY_ROW_MENU | ZPF_KEY_ROW_MAC_MENU, "Shift", ""},
{"Ctrl+4", "Ctrl+4", "IDM_VIEW_DETAILS", ZPF_KEY_ROW_MENU | ZPF_KEY_ROW_MAC_MENU, "Shift", ""},
// macOS keeps Control+F3 and Command+F5 (DIVERGENCES.md, View keys).
{"Ctrl+F3", "Shift+Ctrl+F3", "IDM_VIEW_ARANGE_BY_NAME", ZPF_KEY_ROW_MENU | ZPF_KEY_ROW_MAC_MENU, "Shift+Alt", ""},
{"Ctrl+F4", "Shift+Ctrl+F4", "IDM_VIEW_ARANGE_BY_TYPE", ZPF_KEY_ROW_MENU | ZPF_KEY_ROW_MAC_MENU, "Shift+Alt", ""},
{"Ctrl+F5", "Shift+Ctrl+F5", "IDM_VIEW_ARANGE_BY_DATE", ZPF_KEY_ROW_MENU | ZPF_KEY_ROW_MAC_MENU, "Shift+Alt", ""},
{"Ctrl+F6", "Shift+Ctrl+F6", "IDM_VIEW_ARANGE_BY_SIZE", ZPF_KEY_ROW_MENU | ZPF_KEY_ROW_MAC_MENU, "Shift+Alt", ""},
{"Ctrl+F7", "Shift+Ctrl+F7", "IDM_VIEW_ARANGE_NO_SORT", ZPF_KEY_ROW_MENU | ZPF_KEY_ROW_MAC_MENU, "Shift+Alt", ""},
{"F9", "F9", "IDM_VIEW_TWO_PANELS", ZPF_KEY_ROW_MENU | ZPF_KEY_ROW_MAC_MENU | ZPF_KEY_ROW_PATH_BOX, "", ""},
{"\\", "\\", "IDM_OPEN_ROOT_FOLDER", ZPF_KEY_ROW_MENU, "", ""},
{"Backspace", "Backspace", "IDM_OPEN_PARENT_FOLDER", ZPF_KEY_ROW_MENU, "Shift+Ctrl+Alt", "Shift+Ctrl+Alt+Control"},
{"Alt+F12", "Alt+F12", "IDM_FOLDERS_HISTORY", ZPF_KEY_ROW_MENU | ZPF_KEY_ROW_MAC_MENU | ZPF_KEY_ROW_PATH_BOX, "", ""},
{"Ctrl+R", "Ctrl+R", "IDM_VIEW_REFRESH", ZPF_KEY_ROW_MENU | ZPF_KEY_ROW_MAC_MENU, "Shift+Alt", "Shift+Alt+Control"},
{"F1", "F1", "IDM_HELP_CONTENTS", ZPF_KEY_ROW_MENU | ZPF_KEY_ROW_MAC_MENU | ZPF_KEY_ROW_PATH_BOX, "", ""},
// The keys no hint names: upstream's list (PanelKey.cpp OnKeyDown, Panel.cpp
// CMyListView), its path box (CMyComboBoxEdit::OnMessage) and 7zpfm's.
{"Shift+Del", "Shift+Del", "ZPF_PERMANENT_DELETE", ZPF_KEY_ROW_MAC_MENU | ZPF_KEY_ROW_REFUSAL, "Ctrl+Alt", ""},
{"Shift+F4", "Shift+F4", "IDM_CREATE_FILE", ZPF_KEY_ROW_REFUSAL, "", ""},
// A Mac's F3 is Mission Control unless Fn is held (DIVERGENCES.md).
{"", "Ctrl+Y", "IDM_FILE_VIEW", 0, "", ""},
{"Shift+F5", "Shift+F5", "ZPF_COPY_SAME", ZPF_KEY_ROW_MAC_MENU, "", ""},
{"Shift+F6", "Shift+F6", "ZPF_MOVE_SAME", ZPF_KEY_ROW_MAC_MENU | ZPF_KEY_ROW_REFUSAL, "", ""},
{"/", "/", "IDM_OPEN_ROOT_FOLDER", 0, "", ""},
{"Ctrl+PgUp", "Control+PgUp", "IDM_OPEN_PARENT_FOLDER", 0, "", ""},
{"Tab", "Tab", "ZPF_SWITCH_PANEL", 0, "Shift+Ctrl+Alt", "Shift+Ctrl+Alt+Control"},
// macOS keeps Option+Command with the arrows for the list (DIVERGENCES.md).
{"Alt+Up", "Alt+Up", "ZPF_SAME_FOLDER", 0, "Shift+Ctrl", "Shift+Control"},
{"Alt+Left", "Alt+Left", "ZPF_SUB_FOLDER", 0, "Shift+Ctrl", "Shift+Control"},
{"Alt+Right", "Alt+Right", "ZPF_SUB_FOLDER", 0, "Shift+Ctrl", "Shift+Control"},
{"Alt+F1", "Alt+F1", "ZPF_PATH_LEFT", ZPF_KEY_ROW_PATH_BOX, "", ""},
{"Alt+F2", "Alt+F2", "ZPF_PATH_RIGHT", ZPF_KEY_ROW_PATH_BOX, "", ""},
// 7zpfm's: the desktops keep Alt+F1 and Alt+F2 (DIVERGENCES.md).
{"Ctrl+L", "Ctrl+L", "ZPF_PATH", ZPF_KEY_ROW_MAC_MENU | ZPF_KEY_ROW_PATH_BOX, "", "Shift+Alt+Control"},
{"Menu", "", "ZPF_CONTEXT_MENU", 0, "", ""},
{"Shift+F10", "Shift+F10", "ZPF_CONTEXT_MENU", 0, "", ""},
{"Ctrl+W", "Ctrl+W", "IDCLOSE", ZPF_KEY_ROW_MAC_MENU | ZPF_KEY_ROW_PATH_BOX, "Shift+Alt", ""},
{"Ctrl+A", "Ctrl+A", "IDM_SELECT_ALL", ZPF_KEY_ROW_MAC_MENU, "Shift+Alt", "Alt+Control"},
{"", "Shift+Ctrl+A", "IDM_DESELECT_ALL", ZPF_KEY_ROW_MAC_MENU, "", "Alt+Control"},
{"Ctrl+5", "Ctrl+5", "ZPF_VIEW_TREE", ZPF_KEY_ROW_MAC_MENU, "Shift", ""},
// A PC keyboard's Insert is a Mac's Help key.
{"Ctrl+Ins", "Control+Ins", "IDM_EDIT_COPY", 0, "", "Ctrl"},
{"Shift+Ins", "Shift+Ins", "IDM_EDIT_PASTE", 0, "", "Ctrl"},
