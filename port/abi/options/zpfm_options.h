/* Options and the panels' preferences, as upstream's file manager reads and
   saves them (CFmSettings in RegistryUtils.cpp; SettingsPage.cpp,
   FoldersPage.cpp, EditPage.cpp): each key's type and default, the rules that
   read a stored value, a page's changes saved together, and the words of a
   failure. Internal static seam; the frozen dynamic ABI is unchanged. */
#ifndef ZPFM_OPTIONS_H
#define ZPFM_OPTIONS_H
#include "../zpfm.h"
#include "../extract/zpfm_extract.h"
#include "../zpfm_settings.h"
#include "../text/zpfm_text.h"
#ifdef __cplusplus
extern "C" {
#endif
#define ZPF_OPTIONS_ABI_VERSION INT64_C(1)
int64_t zpf_options_abi_version(void);

/* A key Options shows or the panels read: its type (ZPFM_SETTING_*) and the
   value used while nothing is saved. Upstream's display options are all off
   but Show real file icons, which 7zpfm keeps on (DIVERGENCES.md: its "off"
   shows one icon for every file); the time level is 1 (minutes), as
   upstream's panel starts. NULL for any other key. */
typedef struct ZpfOption {
  const char *key;
  int64_t type;
  int64_t fallback;
} ZpfOption;
const ZpfOption *zpf_option(const char *key);
/* A numeric option as Options shows it, from get's result read and its number:
   the number read, or the default when nothing is saved (NOT_FOUND), with
   upstream's load rules: Options/WorkDirType outside 0 to 2, or 2 when the
   folder has no path (no_path 1), is 0; Extraction/MemLimit 0 or UINT32_MAX
   is 0 (no limit); FM/TimePrecision is taken to 0 to 4. Returns ZPFM_OK, or
   read when it is a failure, with the default in *out. */
int64_t zpf_option_number(const char *key, int64_t read, int64_t number, int64_t no_path, int64_t *out);

/* The panels' preferences, read with get (zpfm_settings_get, or a frontend's
   own reader): each from its key, or its default when nothing is saved or the
   key cannot be read; with get NULL, the defaults alone (a panel before its
   first read). Returns ZPFM_OK, or the result of the first key that cannot be
   read, named in *failed_key (a static string); the panel says so
   (ZPF_SETTINGS_FAILED_PANEL). */
typedef struct ZpfPanelOptions {
  int64_t show_dots;
  int64_t real_icons;
  int64_t full_row;
  int64_t show_grid;
  int64_t single_click;
  int64_t alternative;
  int64_t time_precision; /* 0 to 4: day, minute, second, 100 ns, 1 ns */
  int64_t time_utc;
} ZpfPanelOptions;
int64_t zpf_panel_options(ZpfExtractSettingsGet get, ZpfPanelOptions *out, const char **failed_key);
/* The Time menu's choice, key FM/TimePrecision (0 to 4) or FM/TimeUTC (0 or
   1), as upstream keeps it in memory, never saving it: taken for the rest of
   the process, so zpf_panel_options (with get) gives it from then on, saved or
   not, and saved with set. Returns ZPFM_OK, or the save's result, which the
   panel says (ZPF_SETTINGS_FAILED_DISPLAY). */
int64_t zpf_time_format_choose(ZpfExtractSettingsSet set, const char *key, int64_t value);

/* The 7-Zip page's values, as upstream's CContextMenuInfo (ZipRegistry.cpp)
   reads them, read with get as zpf_panel_options reads its keys:
   Options/CascadedMenu (on: the 7-Zip submenu; off: its items in the menu
   itself), Options/MenuIcons (off), Options/ElimDupExtract (on: Extract to
   leaves out a duplicated root folder) and Options/ContextMenu (the items
   shown, ZPF_CONTEXT_MENU_* bits of commands/zpfm_command_gate.h; every one
   while nothing is saved). The page saves a value only once its control has
   changed, as upstream's CBoolPair. */
typedef struct ZpfContextMenuOptions {
  int64_t cascaded;
  int64_t icons;
  int64_t elim_dup;
  int64_t flags;
} ZpfContextMenuOptions;
int64_t zpf_context_menu_options(ZpfExtractSettingsGet get, ZpfContextMenuOptions *out,
                                 const char **failed_key);

/* The Folders page's working folder as upstream's NWorkDir::CInfo::Load
   (ZipRegistry.cpp) reads it, the values archive updates use, read with get
   as zpf_panel_options reads its keys: mode from Options/WorkDirType (0 the
   system temp folder, 1 beside the archive, 2 the folder saved in
   Options/WorkDirPath), removable_only from Options/TempRemovableOnly, and
   path_saved 1 when the page shows the saved Options/WorkDirPath (the caller
   reads its text). While no Options/WorkDirType is saved all three are the
   defaults (0, on, no path), a saved TempRemovableOnly included, as
   upstream's Load returns early; a type outside 0 to 2 is 0, and 2 with no
   path saved is 0. The page saves the three together whenever one of its
   controls changes, as upstream's OnApply, so the page and archive updates
   agree. */
typedef struct ZpfWorkDirOptions {
  int64_t mode;
  int64_t removable_only;
  int64_t path_saved;
} ZpfWorkDirOptions;
int64_t zpf_work_dir_options(ZpfExtractSettingsGet get, ZpfWorkDirOptions *out, const char **failed_key);

/* The System page's toggle, upstream's CSystemPage::ChangeState: the cells
   of rows (indices into cells) change together, as a click, Space or the
   "+" button changes the selected rows. A cell is CLEAR (no default),
   OTHER (another program's, as the page opened: other is 1) or SEVENZIP
   (7zpfm's). Each row's next state is SEVENZIP after CLEAR or OTHER,
   CLEAR after SEVENZIP, and OTHER after a CLEAR row whose program held it;
   the rows then all take the first of OTHER, SEVENZIP, CLEAR that one of
   them would, except that OTHER changes only rows another program held, and
   SEVENZIP leaves such a row alone while a CLEAR row is among them. Where a
   type cannot be left without a default (can_clear 0: macOS), a row that
   would be CLEAR goes back to its program, or stays as it is when none held
   it, unless it was CLEAR as the page opened (initial). Returns OK, or
   INVALID_ARG for an index outside cells. */
#define ZPF_ASSOCIATION_CLEAR INT64_C(0)
#define ZPF_ASSOCIATION_OTHER INT64_C(1)
#define ZPF_ASSOCIATION_SEVENZIP INT64_C(2)
typedef struct ZpfAssociationCell {
  int64_t state;
  int64_t other;
  int64_t initial;
} ZpfAssociationCell;
int64_t zpf_association_toggle(ZpfAssociationCell *cells, int64_t count, const int64_t *rows, int64_t n,
                               int64_t can_clear);

/* A page's changes saved together, as upstream's pages save theirs on Apply:
   in key order (bytewise), each with set (called with user; NULL saves to the
   store, zpfm_settings_set), stopping at the first failure, so the rest stay
   for a retry. A text (STRING) holds length bytes; one that holds a NUL or is
   not UTF-8 refuses the whole draft before anything is saved. done[i] becomes
   1 for each item saved. Returns ZPFM_OK, or the failure's result with
   *failed its item and *failure its kind (ZPF_SETTINGS_FAILED_*). */
typedef struct ZpfSettingDraft {
  const char *key;
  int64_t type;
  int64_t number;
  const char *text;
  int64_t length;
} ZpfSettingDraft;
typedef int64_t (*ZpfSettingSet)(void *user, const char *key, int64_t type, const ZpfmSetting *value);
int64_t zpf_settings_commit(const ZpfSettingDraft *items, int64_t count, ZpfSettingSet set, void *user,
                            int64_t *done, int64_t *failed, int64_t *failure);
/* What a failure says, naming key and the result's reason:
   READ  "Cannot read settings: KEY (REASON). Editing is disabled." (Options;
         the store gives DATA for a value that cannot be read, a text that is
         not UTF-8 included);
   SAVE  "Cannot save settings: KEY (REASON). Earlier changes may have been
         saved. Retry or Cancel.";
   NUL   "Cannot save settings: KEY contains a NUL character.";
   UTF8  "Cannot save settings: KEY contains invalid UTF-8.";
   PANEL "Cannot read settings: KEY (REASON)." (a panel's status line);
         empty (1 byte) while the core's settings store as a whole cannot
         be read, which the startup warning says
         (zpf_settings_store_warning_text), unless the result is NO_MEM or
         TOO_MANY_FILES;
   DISPLAY "Cannot save display settings (REASON)." (a panel's status line:
         a View menu change that applies until 7zpfm closes, as upstream
         applies it, but cannot be saved; KEY is not named).
   Text-result convention (text/zpfm_text.h). */
#define ZPF_SETTINGS_FAILED_READ INT64_C(0)
#define ZPF_SETTINGS_FAILED_SAVE INT64_C(1)
#define ZPF_SETTINGS_FAILED_NUL INT64_C(2)
#define ZPF_SETTINGS_FAILED_UTF8 INT64_C(3)
#define ZPF_SETTINGS_FAILED_PANEL INT64_C(4)
#define ZPF_SETTINGS_FAILED_DISPLAY INT64_C(5)
int64_t zpf_settings_failure_text(int64_t failure, const char *key, int64_t result, ZpfTextLookup lookup,
                                  void *user, char *out, int64_t capacity);

/* Options' dictionary limit for RAR (Extraction/MemLimit, in GB), as
   upstream's Settings page: the arrows go from 1 to *most (64 when the RAM
   is unknown, else the RAM in GB less 1, at most 16384); a typed value is
   taken from 0 to *typed (1 << 30), as zpf_memory_limit_parse takes it, and
   0 reads back as no limit. out is the unit after the field: "GB / N GB
   (RAM)" (the RAM rounded to the nearest GB, at least 1), or "GB" when the
   RAM is unknown. Text-result convention. */
int64_t zpf_memory_limit_field(int64_t *most, int64_t *typed, ZpfTextLookup lookup, void *user, char *out,
                               int64_t capacity);

/* The Options dialog as upstream's OptionsDialog lays it out
   (port/specs/options_layout.inc), one row each, for every frontend:
   - kind "page" opens a page, label its title: System, 7-Zip, Folders,
     Editor, Settings and Language, in upstream's order; value 1 when the
     page does its own work on Apply: the associations, and the shell menu
     where the platform writes it then (Linux's service menus; macOS
     registers Finder Services at once);
   - then the page's controls in its order, each bound to key, saved as
     type (ZPFM_SETTING_*) and read with upstream's rules (zpf_option_number;
     zpf_work_dir_options for the working folder): "check" a check box
     (BOOL); "radio" one of the buttons that set key to value; "path" the
     working folder's field and its "...", enabled while the radio of value
     is chosen; "list" the 7-Zip page's items, key the checked rows' bits
     (zpf_context_menu_row); "program" an Editor command and its "..."
     (zpf_command_browse_start, launch/zpfm_external.h); "limit" the
     dictionary limit's check box and field, the field showing value while
     no limit is set, its arrows from least to zpf_memory_limit_field's
     most; "language" the language list (zpf_language_list_open);
   - and the controls without a key: "text" a line of words; "shell" the
     shell menu's own control, the platform's (Linux's service menus).
   Rows of one nonzero group are saved together whenever one of them
   changes, as upstream's Folders page; any other keyed row only once its
   control changed. Apply saves every page's values in one commit
   (zpf_settings_commit), then does each page's own work in this order; the
   first failure is said and the dialog stays open. id is upstream's
   resource symbol (ZPF_ for 7zpfm's own), name the control's name in every
   frontend (as the project's tests name it), label in English
   as upstream words it, translated by the frontend. The strings are
   static. */
typedef struct ZpfOptionsRow {
  const char *kind;
  const char *id;
  const char *name;
  const char *label;
  const char *key;
  int64_t type;
  int64_t value;
  int64_t least;
  int64_t group;
} ZpfOptionsRow;
int64_t zpf_options_layout_count(void);
int64_t zpf_options_layout_row(int64_t index, ZpfOptionsRow *out);

/* The System page's rows as the page holds them: cell as Apply would leave
   it, was as the page opened or last applied, and group the row's file type
   (rows of one group are one association, as tbz and tbz2), or -1 for a row
   7zpfm cannot take (the system gives its extension to another kind of
   file). */
typedef struct ZpfAssociationRow {
  ZpfAssociationCell cell;
  ZpfAssociationCell was;
  int64_t group;
} ZpfAssociationRow;
/* A click on a row's cell (that row), or Space, Return or "+" (the
   selection, or every row with none selected: n 0), as upstream's
   ChangeState takes them: the chosen rows with every other row of their
   groups, those of group -1 left out, toggled together
   (zpf_association_toggle), held until Apply. Returns OK, NOT_FOUND when
   no row could change, or INVALID_ARG. */
int64_t zpf_association_choose(ZpfAssociationRow *rows, int64_t count, const int64_t *chosen, int64_t n,
                               int64_t can_clear);
/* Apply's per-row outcome, as upstream's OnApply: set gets the rows whose
   cell changed, the first of each group (n rows, in order, all at once), to
   make each the default it shows (another program's, 7zpfm's or none), and
   marks each done (1) or not; every row is tried. Each changed row of a
   group whose row was done is applied (was and initial become it), any
   other shows its old state again. Returns OK when none changed, else set's
   result (its failure in the frontend's words). */
typedef int64_t (*ZpfAssociationSet)(void *user, const int64_t *rows, int64_t n, int64_t *done);
int64_t zpf_association_apply(ZpfAssociationRow *rows, int64_t count, ZpfAssociationSet set, void *user);
#ifdef __cplusplus
}
#endif
#endif
