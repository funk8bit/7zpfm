#ifndef ZPFM_COMMAND_GATE_H
#define ZPFM_COMMAND_GATE_H
#include "../zpfm.h"
#include "../text/zpfm_text.h"
#ifdef __cplusplus
extern "C" {
#endif
/* Internal static flat-C component; the dynamic ABI is unchanged. */
/* Whether a command can run in folder, and why not, for every frontend: the
   rules of zpfm_command_state (zpfm.h: flags and reasons) by the command's
   symbol. Besides the registry's symbols it answers the toolbar's
   "kMenuCmdID_Toolbar_Add", "kMenuCmdID_Toolbar_Extract" and
   "kMenuCmdID_Toolbar_Test", the clipboard's "IDM_EDIT_CUT", "IDM_EDIT_COPY"
   and "IDM_EDIT_PASTE" (ZPFM_CMD_CLIPBOARD_FILES), and the 7-Zip entries'
   Checksum : Test, "ZPF_CHECKSUM_TEST". *detail is the
   ZPF_OPERATION_MUTATION_* reason when *reason is 15, else 0. An unknown
   symbol is INVALID_ARG. Nothing is opened: an archive view's answer comes
   from the archive the folder has open (zpf_archive_write_state). */
int64_t zpf_command_gate(const char *symbol, ZpfmFolder *folder, int64_t flags, int64_t *reason,
    int64_t *detail);
/* zpf_command_gate for count commands at once, as a menu bar asks them: the
   folder, its selection and the archive's write state are read once. For
   each i, results[i] is what zpf_command_gate returns for symbols[i] with
   flags[i] (INVALID_ARG for an unknown symbol; a state that cannot be read
   is that command's failure), reasons[i] and details[i] its answer. Returns
   OK, INVALID_ARG for missing arrays, or NO_MEM, which ends the call. */
int64_t zpf_command_gates(ZpfmFolder *folder, int64_t count, const char *const *symbols, const int64_t *flags,
    int64_t *results, int64_t *reasons, int64_t *details);
/* What a key, Enter or a double-click says when the command it asks for is
   refused (zpf_command_gate's reason and detail), in the lookup's words, as
   upstream's keys say it (CheckBeforeUpdate): for "IDM_RENAME",
   "IDM_DELETE" (Shift's permanent delete too), "IDM_CREATE_FOLDER",
   "IDM_CREATE_FILE", "IDM_COMMENT" and "IDM_MOVE_TO" (Move to Same too) the
   operation's title, a line break and why (zpf_command_gate_text); for
   "IDM_OPEN" why alone. Empty, the key doing nothing as a disabled menu item
   does, for any other command; for a refusal about the selection (7 one item
   needed, 16 none, 17 a folder among them) or nothing to transfer (11, which
   is also Volumes and a missing transfer capability), where upstream's
   command then does nothing; for a non-action (1) or no folder (3); and in a
   checksum file's view (5) but for Move To, as upstream's Open, Create
   Folder, Create File and Comment return at once there (IsHashFolder).
   Text-result convention. */
int64_t zpf_command_refusal_text(const char *symbol, int64_t reason, int64_t detail, ZpfTextLookup lookup,
    void *user, char *out, int64_t capacity);
/* The hash methods of the CRC menus in upstream's order (resource.rc,
   ContextMenu.cpp g_HashCommands), index 0 to 10: method is what the
   checksum functions take, label what a menu shows. NOT_FOUND past the last.
   The strings are static. */
int64_t zpf_hash_method(int64_t index, const char **method, const char **label);
/* The items of the 7-Zip page's list (upstream's ContextMenuFlags.h), the
   bits of Options/ContextMenu (options/zpfm_options.h). */
#define ZPF_CONTEXT_MENU_EXTRACT INT64_C(0x1)
#define ZPF_CONTEXT_MENU_EXTRACT_HERE INT64_C(0x2)
#define ZPF_CONTEXT_MENU_EXTRACT_TO INT64_C(0x4)
#define ZPF_CONTEXT_MENU_TEST INT64_C(0x10)
#define ZPF_CONTEXT_MENU_OPEN INT64_C(0x20)
#define ZPF_CONTEXT_MENU_OPEN_AS INT64_C(0x40)
#define ZPF_CONTEXT_MENU_COMPRESS INT64_C(0x100)
#define ZPF_CONTEXT_MENU_COMPRESS_TO_7Z INT64_C(0x200)
#define ZPF_CONTEXT_MENU_COMPRESS_EMAIL INT64_C(0x400)
#define ZPF_CONTEXT_MENU_COMPRESS_TO_7Z_EMAIL INT64_C(0x800)
#define ZPF_CONTEXT_MENU_COMPRESS_TO_ZIP INT64_C(0x1000)
#define ZPF_CONTEXT_MENU_COMPRESS_TO_ZIP_EMAIL INT64_C(0x2000)
#define ZPF_CONTEXT_MENU_CRC_CASCADED INT64_C(0x40000000)
#define ZPF_CONTEXT_MENU_CRC INT64_C(0x80000000)
/* The 7-Zip page's list, upstream's rows in its order (MenuPage.cpp
   kMenuItems): index's bit and its words in the lookup's words ("Open
   archive", "Open archive >", "Extract to <Folder>", "Add to <Archive>.7z",
   "CRC SHA >", "7-Zip > CRC SHA >" and the others). Text-result convention;
   NOT_FOUND past the last row. */
int64_t zpf_context_menu_row(int64_t index, int64_t *bit, ZpfTextLookup lookup, void *user, char *out,
    int64_t capacity);
/* The 7-Zip submenu, as upstream's context menu composes it in 7zFM
   (ContextMenu.cpp QueryContextMenu): for the folder's operated items, only
   the entries that apply and whose bit of flags (ZPF_CONTEXT_MENU_*, the
   7-Zip page's list) is set, in upstream's order, each worded in the
   lookup's words. On disk:
   - for one file that is not in the exclusion list (kExtractExcludeExtensions),
     OPEN and the OPEN_AS submenu of parsers (argument "*", "#", "#:e", "7z",
     "zip", "cab", "rar"), which starts with OPEN itself when OPEN is off;
   - when no item is a folder and none is in that list, or with
     ZPF_SEVENZIP_EXTENDED (Shift held as the menu opened: upstream's extended
     verbs) whatever their names, EXTRACT, EXTRACT_HERE, EXTRACT_TO and TEST;
   - ADD, EMAIL, then ADD_TO and EMAIL_TO for "7z" and "zip" (argument), an
     ADD_TO left out when it would be the first item's own name, ignoring case;
   - the CRC submenu (either CRC bit): HASH per method (argument), a
     SEPARATOR, GENERATE and CHECKSUM_TEST.
   In an archive's view (DIVERGENCES.md): EXTRACT, EXTRACT_HERE, EXTRACT_TO,
   TEST and the CRC submenu's HASH entries. A folder is a folder as the listing
   says. level is 0 in the submenu, 1 in the OPEN_AS or CRC submenu before it.
   outside is 1 for the entries upstream puts after the 7-Zip submenu, in the
   menu that holds it: the CRC submenu, unless mode has ZPF_SEVENZIP_CASCADED
   and flags ZPF_CONTEXT_MENU_CRC_CASCADED. With ZPF_SEVENZIP_CASCADED off
   (the 7-Zip page's Cascaded) a frontend puts a separator and then every
   entry in that menu itself, as upstream. With no entries, *reason says why
   (zpfm_command_state's reasons: 16 nothing selected, 14 the archive
   changed, 19 another kind of folder, 2 a capability missing). The menu owns
   its strings until it is freed. */
#define ZPF_SEVENZIP_CASCADED INT64_C(1)
#define ZPF_SEVENZIP_EXTENDED INT64_C(2)
#define ZPF_SEVENZIP_OPEN INT64_C(1)
#define ZPF_SEVENZIP_OPEN_AS INT64_C(2)
#define ZPF_SEVENZIP_EXTRACT INT64_C(3)
#define ZPF_SEVENZIP_EXTRACT_HERE INT64_C(4)
#define ZPF_SEVENZIP_EXTRACT_TO INT64_C(5)
#define ZPF_SEVENZIP_TEST INT64_C(6)
#define ZPF_SEVENZIP_ADD INT64_C(7)
#define ZPF_SEVENZIP_EMAIL INT64_C(8)
#define ZPF_SEVENZIP_ADD_TO INT64_C(9)
#define ZPF_SEVENZIP_EMAIL_TO INT64_C(10)
#define ZPF_SEVENZIP_CRC INT64_C(11)
#define ZPF_SEVENZIP_HASH INT64_C(12)
#define ZPF_SEVENZIP_SEPARATOR INT64_C(13)
#define ZPF_SEVENZIP_GENERATE INT64_C(14)
#define ZPF_SEVENZIP_CHECKSUM_TEST INT64_C(15)
typedef struct ZpfSevenZipEntry {
  int64_t command; /* ZPF_SEVENZIP_* */
  int64_t level;
  const char *argument; /* a parser type, "7z"/"zip" or a hash method; "" otherwise */
  const char *label;
  int64_t outside;
} ZpfSevenZipEntry;
typedef struct ZpfSevenZipMenu ZpfSevenZipMenu;
int64_t zpf_sevenzip_menu(ZpfmFolder *folder, int64_t flags, int64_t mode, ZpfTextLookup lookup, void *user,
    ZpfSevenZipMenu **out, int64_t *reason);
int64_t zpf_sevenzip_menu_count(const ZpfSevenZipMenu *menu);
int64_t zpf_sevenzip_menu_entry(const ZpfSevenZipMenu *menu, int64_t index, ZpfSevenZipEntry *out);
void zpf_sevenzip_menu_free(ZpfSevenZipMenu *menu);
/* The menu bar as upstream's IDM_MENU lays it out (resource.rc, without the
   CE parts; port/specs/menu_layout.inc), one row each, for every frontend:
   kind "popup" (symbol names it), "item", "separator", "break" (a column
   break) or "end" (closes the last popup); label is upstream's, with its '&'
   mnemonic, and hint its key text. checked marks a radio item upstream checks
   at start. The strings are static. */
typedef struct ZpfMenuRow {
  const char *kind;
  const char *symbol;
  const char *label;
  const char *hint;
  int64_t checked;
} ZpfMenuRow;
int64_t zpf_menu_layout_count(void);
int64_t zpf_menu_layout_row(int64_t index, ZpfMenuRow *out);
/* 7zpfm's own menu rows, which upstream's layout lacks, for every frontend
   (port/specs/menu_own.inc), one row each:
   - kind "item": an item placed after the row whose symbol place names (a
     row of zpf_menu_layout_row, or one before it in this table): Tree view's
     Tree View, Expand All and Collapse All after Details; Cut, Copy and Paste
     at the end of the Edit menu;
   - kind "sort": the layout's row symbol sorts by id, a metadata id
     (ZPF_META_*, metadata/zpfm_metadata.h), as upstream's
     SortItemsWithPropID takes its PROPID;
   - kind "time": a row of the Time submenu (the popup place), in order, in
     place of upstream's placeholder item (IDM_VIEW_TIME): id is the level
     its label shows the time now at (zpf_time_menu_text,
     display/zpfm_display.h), which FM/TimePrecision keeps, and its place in
     the submenu;
   - kind "utc": the Time submenu's UTC item (FM/TimeUTC), after them; id is
     its place in the submenu.
   label is in English with its '&' mnemonic, translated by the frontend as
   the layout's labels are; "" for a "sort" row (the layout's row has one) and
   a "time" row; a "utc" row's "UTC" is shown as it is, as upstream's
   MyLoadMenu.cpp appends it (no catalogue holds it). hint is the key as a menu hint writes it, "" for none. The
   strings are static. */
typedef struct ZpfMenuOwnRow {
  const char *kind;
  const char *place;
  const char *symbol;
  const char *label;
  const char *hint;
  int64_t id;
} ZpfMenuOwnRow;
int64_t zpf_menu_own_count(void);
int64_t zpf_menu_own_row(int64_t index, ZpfMenuOwnRow *out);
/* The panel's context menu, as upstream's CPanel::OnContextMenu lays it out
   (PanelMenu.cpp CreateFileMenu, MyLoadMenu.cpp CFileMenu::Load with
   programMenu false), one row each, for every frontend:
   - kind "sevenzip", first: the 7-Zip entries as the menu opens
     (zpf_sevenzip_menu): with ZPF_SEVENZIP_CASCADED the "7-Zip" submenu and
     the entries outside it, otherwise a separator and then every entry, in
     this menu itself; nothing when none apply. The File menu's commands follow
     them without a separator, as upstream's;
   - kinds "item", "separator" and "popup" (a submenu taken whole, the CRC
     menu): the File menu's rows (zpf_menu_layout_row) in order, but Exit
     (IDCLOSE), its trailing separators dropped;
   - tree 1, last: the rows shown in Tree view only, a separator and Tree
     view's Expand All and Collapse All (zpf_menu_own_row's symbols).
   symbol names the File menu's row or the own table's, "" for the others.
   Shift held as the menu is asked for asks for the extended entries
   (ZPF_SEVENZIP_EXTENDED); from the keyboard (ZPF_CONTEXT_MENU) it opens at
   the focused row. The strings are static. The table is fixed: the count is
   never negative, and a row in range is always given. */
typedef struct ZpfContextRow {
  const char *kind;
  const char *symbol;
  int64_t tree;
} ZpfContextRow;
int64_t zpf_context_layout_count(void);
int64_t zpf_context_layout_row(int64_t index, ZpfContextRow *out);
/* What a context menu's entry is for, for every frontend: 7zpfm runs it on
   the panel's items, so an entry chosen after the panel moved or its
   selection changed is refused (DIVERGENCES.md). zpf_context_source keeps,
   as the menu opens, the folder (the object and its path,
   ZPFM_FOLDER_PROP_PATH) and the names (ZPFM_ITEM_PROP_NAME) of its operated
   items (ZPFM_SEL_OPERATED); with names (count of them), those instead: the
   items a desktop's selection names (zpf_cli_desktop_selection), which the
   panel then selects. The source holds no reference to the folder: a
   frontend keeps the folder while the source lives. */
typedef struct ZpfContextSource ZpfContextSource;
int64_t zpf_context_source(ZpfmFolder *folder, const char *const *names, int64_t count,
    ZpfContextSource **out);
/* Whether an entry may run in folder, the folder its panel shows now:
   ZPFM_OK when it is the source's folder at the source's path, its operated
   items have the source's names, and an archive's folder still has the
   archive as it opened it (zpf_archive_write_state); ZPFM_ERR_CHANGED
   otherwise, a NULL folder included, worded by zpf_context_source_text. */
int64_t zpf_context_source_check(const ZpfContextSource *source, ZpfmFolder *folder);
/* ZPFM_ERR_CHANGED's words in the lookup's words, one wording for every
   entry. Text-result convention. */
int64_t zpf_context_source_text(ZpfTextLookup lookup, void *user, char *out, int64_t capacity);
void zpf_context_source_free(ZpfContextSource *source);
/* Every command's key, for every frontend (port/specs/key_layout.inc), one
   row each: the menu's hints and the keys no hint names (upstream's
   PanelKey.cpp, CMyComboBoxEdit and 7zpfm's own). key is the key as a menu
   hint writes it ("Ctrl+PgUp", "Shift+F4"; a single character is the
   character typed), "" where only macOS has the key; mac the key on macOS in
   the same words, Ctrl being Command and Control the Control key, "" where
   macOS has none. symbol is the command's upstream symbol
   (port/specs/commands.inc; IDCLOSE as the menu's), or 7zpfm's own for what
   upstream's keys do without one: ZPF_SWITCH_PANEL (OnTab),
   ZPF_SAME_FOLDER and ZPF_SUB_FOLDER (OnSetSameFolder, OnSetSubFolder),
   ZPF_PATH_LEFT and ZPF_PATH_RIGHT (SetFocusToPath with its list dropped
   down), ZPF_PATH (the current panel's path box), ZPF_CONTEXT_MENU (the
   list's context menu at its focused row), ZPF_COPY_SAME and ZPF_MOVE_SAME
   (OnCopy's copyToSame), ZPF_PERMANENT_DELETE (DeleteItems(false)) and
   ZPF_VIEW_TREE (Tree view). flags:
   - ZPF_KEY_ROW_MENU: the menu's hint names the key, and the menu item takes
     it;
   - ZPF_KEY_ROW_MAC_MENU: on macOS a menu item takes the key;
   - ZPF_KEY_ROW_REFUSAL: pressed where its command cannot run, the key says
     why in a box (upstream's CheckBeforeUpdate) where the gate refuses it;
   - ZPF_KEY_ROW_PATH_BOX: the path box passes the key to the window
     (upstream's accelerators and CMyComboBoxEdit's keys); it keeps every
     other key.
   also names the modifiers the key may be held with besides its own, on
   Linux, as upstream's test for the key ignores them ("Shift+Ctrl+Alt":
   Backspace goes up whatever is held); mac_also on macOS, in mac's words
   ("Control" the Control key). A key pressed exactly as a row writes it is
   that row's, before any row it matches only with modifiers its also allows.
   The strings are static. */
#define ZPF_KEY_ROW_MENU INT64_C(1)
#define ZPF_KEY_ROW_MAC_MENU INT64_C(2)
#define ZPF_KEY_ROW_REFUSAL INT64_C(4)
#define ZPF_KEY_ROW_PATH_BOX INT64_C(8)
typedef struct ZpfKeyRow {
  const char *key;
  const char *mac;
  const char *symbol;
  int64_t flags;
  const char *also;
  const char *mac_also;
} ZpfKeyRow;
int64_t zpf_key_layout_count(void);
int64_t zpf_key_layout_row(int64_t index, ZpfKeyRow *out);
/* The toolbars' buttons, as upstream's g_ArchiveButtons and
   g_StandardButtons (App.cpp), one row each in order: toolbar 0 is the
   Archive toolbar, 1 the Standard toolbar; symbol the command (the menu's,
   or upstream's kMenuCmdID_Toolbar_Add, _Extract and _Test); words the
   button's text in English, translated by the frontend as the menu's labels
   are. Each toolkit draws the icons. The strings are static. */
typedef struct ZpfToolbarRow {
  int64_t toolbar;
  const char *symbol;
  const char *words;
} ZpfToolbarRow;
int64_t zpf_toolbar_layout_count(void);
int64_t zpf_toolbar_layout_row(int64_t index, ZpfToolbarRow *out);
/* zpf_command_gate's reason and detail in the lookup's words: an archive that
   cannot be changed as zpf_operation_mutation_reason_text words it. */
int64_t zpf_command_gate_text(int64_t reason, int64_t detail, ZpfTextLookup, void *, char *, int64_t);
#ifdef __cplusplus
}
#endif
#endif
