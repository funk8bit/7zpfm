// 7zpfm's own menu rows, which upstream's layout (menu_layout.inc) lacks
// (zpf_menu_own_row): kind, place, symbol, label, hint, id.
// Tree view, 7zpfm's fifth list mode, after Details, with its Expand All and
// Collapse All for the focused folder, which have no key (DIVERGENCES.md).
{"item", "IDM_VIEW_DETAILS", "ZPF_VIEW_TREE", ZPF_TEXT("&Tree View"), "", 0},
{"item", "ZPF_VIEW_TREE", "ZPF_TREE_EXPAND_ALL", ZPF_TEXT("Expand All"), "", 0},
{"item", "ZPF_TREE_EXPAND_ALL", "ZPF_TREE_COLLAPSE_ALL", ZPF_TEXT("Collapse All"), "", 0},
// The Sort By rows' columns, upstream's PROPIDs (App.cpp SortItemsWithPropID).
{"sort", "", "IDM_VIEW_ARANGE_BY_NAME", "", "", ZPF_META_Name},
{"sort", "", "IDM_VIEW_ARANGE_BY_TYPE", "", "", ZPF_META_Extension},
{"sort", "", "IDM_VIEW_ARANGE_BY_DATE", "", "", ZPF_META_MTime},
{"sort", "", "IDM_VIEW_ARANGE_BY_SIZE", "", "", ZPF_META_Size},
{"sort", "", "IDM_VIEW_ARANGE_NO_SORT", "", "", ZPF_META_NoProperty},
// The Time submenu as upstream fills it (MyLoadMenu.cpp k_TimeLevels): five
// levels, each the time now, then UTC.
{"time", "IDM_VIEW_TIME_POPUP", "ZPF_TIME_DAY", "", "", 0},
{"time", "IDM_VIEW_TIME_POPUP", "ZPF_TIME_MINUTE", "", "", 1},
{"time", "IDM_VIEW_TIME_POPUP", "ZPF_TIME_SECOND", "", "", 2},
{"time", "IDM_VIEW_TIME_POPUP", "ZPF_TIME_100NS", "", "", 3},
{"time", "IDM_VIEW_TIME_POPUP", "ZPF_TIME_1NS", "", "", 4},
{"utc", "IDM_VIEW_TIME_POPUP", "IDM_VIEW_TIME_UTC", "UTC", "", 5},
// The file clipboard's commands, which upstream's resource.rc leaves commented
// out at the top of Edit, at its end (DIVERGENCES.md: Copy puts the files on
// the clipboard too).
{"item", "IDM_DESELECT_BY_TYPE", "IDM_EDIT_CUT", ZPF_TEXT("Cu&t"), "Ctrl+X", 0},
{"item", "IDM_EDIT_CUT", "IDM_EDIT_COPY", ZPF_TEXT("&Copy"), "Ctrl+C", 0},
{"item", "IDM_EDIT_COPY", "IDM_EDIT_PASTE", ZPF_TEXT("&Paste"), "Ctrl+V", 0},
