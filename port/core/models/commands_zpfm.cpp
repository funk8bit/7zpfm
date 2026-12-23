// Command registry: MyLoadMenu.cpp CFileMenu::Load rules, independent of any
// toolkit, and what each command needs to run in a panel, for every frontend.
#define ZPFM_API __attribute__((visibility("default")))
#include "../../abi/archive/zpfm_operation_mutation.h"
#include "../os/ustring_text.hpp"
#include "../../abi/commands/zpfm_command_gate.h"
#include "../../abi/display/zpfm_display.h"
#include "../ops/archive_identity.hpp"
#include "../ops/exception_barrier.hpp"
#include "text.hpp"
#include "../../../vendor/7zip/CPP/Common/UTFConvert.h"
#include "../../abi/naming/zpfm_naming.h"
#include "../../abi/metadata/zpfm_metadata.h"
#include "../ops/zpf_folder.h"
#include <algorithm>
#include <cstring>
#include <memory>
#include <string>
#include <sys/stat.h>
#include <vector>

namespace {
struct Entry {
  int64_t id;
  const char *symbol;
  const char *label;
  int64_t kind, rules;
};
const Entry entries[] = {
#include "../../specs/commands.inc"
};
bool windowCommand(int64_t id) {
  return id == 732 || (id >= 750 && id <= 753) || id == 799 || id == 900 || id == 901 || id == 902 ||
         id == 910 || id == 960 || id == 961;
}
// Commands outside the registry: the toolbar's, the clipboard's (upstream
// comments them out of its Edit menu) and the 7-Zip entries' Checksum : Test.
const char *const extraCommands[] = {"kMenuCmdID_Toolbar_Add",  "kMenuCmdID_Toolbar_Extract",
                                     "kMenuCmdID_Toolbar_Test", "IDM_EDIT_CUT",
                                     "IDM_EDIT_COPY",           "IDM_EDIT_PASTE",
                                     "ZPF_CHECKSUM_TEST"};
bool has(int64_t cap) {
  return (zpfm_caps() & cap) != 0;
}
// What the core reads of a panel's folder, each fact once, however many
// commands ask (zpf_command_gates asks for a whole menu bar).
struct Panel {
  ZpfmFolder *folder;
  bool loaded = false;
  int64_t provider = -1, operated = 0, smart = 0, focus = -1;
  bool readOnly = false, focusFolder = false, hash = false;
  // Upstream's ".." focused, and selected (zpf_display_parent).
  bool dotsFocused = false, dotsSelected = false;
  // The operated items, read in one pass when a command needs them; an
  // archive's selection can be as large as it is.
  bool listed = false;
  std::vector<int64_t> items;
  int folders = -1; // unknown, 0 or 1
  const std::vector<int64_t> &operatedItems() {
    if (!listed) {
      items.resize(size_t(operated));
      int64_t count = 0;
      const int64_t r = zpf_display_selection(folder, ZPFM_SEL_OPERATED, items.data(), operated, &count);
      if (r != ZPFM_OK)
        throw r;
      items.resize(size_t(std::min(count, operated)));
      listed = true;
    }
    return items;
  }
  // A folder among the operated items.
  bool anyFolder() {
    if (folders < 0) {
      folders = 0;
      for (const int64_t item : operatedItems())
        if (folderItem(item)) {
          folders = 1;
          break;
        }
    }
    return folders == 1;
  }
  // An archive view's write state (zpf_archive_write_state), asked once.
  bool asked = false;
  int64_t write = ZPFM_OK, caps = 0, why = 0;
  bool fs() const { return provider == ZPFM_PROVIDER_FS; }
  bool volumes() const { return provider == ZPFM_PROVIDER_VOLUMES; }
  bool archive() const {
    return provider == ZPFM_PROVIDER_ARCHIVE_ROOT || provider == ZPFM_PROVIDER_ARCHIVE_INSIDE;
  }
  bool folderItem(int64_t item) const {
    ZpfmProp p = {};
    const int64_t r = zpfm_folder_get_item_prop(folder, item, ZPFM_ITEM_PROP_IS_FOLDER, &p, nullptr, 0);
    if (r != ZPFM_OK)
      throw r;
    return p.kind == ZPFM_KIND_BOOL && p.v.i64 != 0;
  }
  void read() {
    if (loaded)
      return;
    ZpfmProp p = {};
    int64_t r = zpfm_folder_get_prop(folder, ZPFM_FOLDER_PROP_PROVIDER, &p, nullptr, 0);
    if (r != ZPFM_OK)
      throw r;
    provider = p.v.i64;
    r = zpfm_folder_get_prop(folder, ZPFM_FOLDER_PROP_READ_ONLY, &p, nullptr, 0);
    if (r != ZPFM_OK)
      throw r;
    readOnly = p.kind == ZPFM_KIND_BOOL && p.v.i64 != 0;
    if ((r = zpfm_folder_sel_count(folder, ZPFM_SEL_OPERATED, &operated)) != ZPFM_OK ||
        (r = zpfm_folder_sel_count(folder, ZPFM_SEL_OPERATED_SMART, &smart)) != ZPFM_OK ||
        (r = zpfm_folder_sel_focus(folder, &focus)) != ZPFM_OK)
      throw r;
    if (focus >= 0)
      focusFolder = folderItem(focus);
    if (folder->Sel && folder->Sel->Dots) {
      dotsFocused = folder->Sel->DotsFocused;
      dotsSelected = folder->Sel->DotsSelected;
    }
    hash = archive() && zpf_archive_is_hash(folder);
    loaded = true; // a read that failed is read again
  }
  void askWrite() {
    if (!asked) {
      asked = true;
      write = zpf_archive_write_state(folder, &caps, &why);
    }
  }
  // 0 when the archive can make the change cap; else 14 (changed) or 15 with
  // the reason in why. A view the core keeps no identity of cannot be changed
  // (12); a state that cannot be read otherwise is the gate's result, which
  // says why.
  int64_t archiveWrite(int64_t cap) {
    askWrite();
    if (write == ZPFM_ERR_CHANGED)
      return 14;
    if (write == ZPFM_ERR_NOT_SUPPORTED)
      return 12;
    if (write != ZPFM_OK)
      throw write;
    if (caps & cap)
      return 0;
    return why ? 15 : 12;
  }
  // 14 when the archive changed since it was opened. A command that reads
  // the archive needs no more: whether it could be changed does not matter,
  // and out of memory ends the call.
  int64_t archiveCurrent() {
    askWrite();
    if (write == ZPFM_ERR_NO_MEM)
      throw write;
    return write == ZPFM_ERR_CHANGED ? 14 : 0;
  }
};

int64_t gate(const char *symbol, int64_t id, int64_t kind, int64_t rules, Panel &p, int64_t flags,
             int64_t &detail) {
  if (kind)
    return 1;
  if (!(flags & ZPFM_CMD_WIRED))
    return 2;
  if (!p.folder && !windowCommand(id))
    return 3;
  if (!p.folder)
    return 0;
  p.read();
  const auto is = [&](const char *name) {
    return !std::strcmp(symbol, name);
  };
  const bool hashView = (flags & ZPFM_CMD_HASH_FOLDER) || p.hash;
  const bool oneFile = p.fs() && p.operated == 1 && !p.anyFolder();
  // The registry's rules, as upstream's CFileMenu::Load. An archive view's
  // read-only state is its write state below, which says why.
  if ((rules & 1) && p.readOnly && !p.archive())
    return 4;
  if ((rules & 2) && hashView)
    return 5;
  if ((rules & 4) && !oneFile)
    return 6;
  if ((rules & 8) && p.operated != 1)
    return 7;
  if ((rules & 16) && (!(flags & ZPFM_CMD_ALT_SUPPORTED) || !has(ZPFM_CAP_ALT_STREAMS)))
    return 8;
  if ((rules & 32) && !(flags & ZPFM_CMD_DIFF_CONFIGURED))
    return 9;
  const auto writes = [&](int64_t cap) {
    const int64_t r = p.archiveWrite(cap);
    detail = r == 15 ? p.why : 0;
    return r;
  };
  // A command on the items of an archive view needs the archive as it was
  // opened.
  const auto current = [&] {
    return p.archive() ? p.archiveCurrent() : 0;
  };
  if (is("IDM_OPEN") || is("IDM_OPEN_OUTSIDE")) {
    // Open opens "..", focused and selected, first, and Open Outside with
    // nothing else selected (OpenSelectedItems): a folder on disk, which an
    // archive's own view has above it too.
    if (!p.operated) {
      if (!p.dotsFocused || !p.dotsSelected)
        return 16;
      if (is("IDM_OPEN"))
        return 0;
      return !p.fs() && p.provider != ZPFM_PROVIDER_ARCHIVE_ROOT ? 17 : has(ZPFM_CAP_LAUNCH) ? 0 : 2;
    }
    if (is("IDM_OPEN_OUTSIDE") && p.volumes())
      return 19;
    if (!p.volumes() && !has(ZPFM_CAP_LAUNCH))
      return 2;
    // A folder of an archive cannot be handed to another program.
    if (is("IDM_OPEN_OUTSIDE") && p.archive() && p.anyFolder())
      return 17;
    return current();
  }
  // Open Inside, * and # act on the focused item, whatever is marked: a folder
  // is entered, and ".." goes up, a folder (OpenFocusedItemAsInternal). In
  // Volumes too, a volume entered: 7zFM's File menu disables none of them in
  // its drives folder, whose drives are folders (MyLoadMenu.cpp
  // CFileMenu::Load, FSDrives.cpp kpidIsDir).
  if (is("IDM_OPEN_INSIDE") || is("IDM_OPEN_INSIDE_ONE") || is("IDM_OPEN_INSIDE_PARSER"))
    return p.focus < 0 ? (p.dotsFocused ? 0 : 16) : current();
  if (is("IDM_FILE_VIEW") || is("IDM_FILE_EDIT")) {
    if (!p.fs() && !p.archive())
      return 19;
    // As upstream's EditItem, View on disk with folders among the operated
    // items counts their totals (zpf_metadata_scan_operated).
    if (is("IDM_FILE_VIEW") && p.fs() && p.operated && p.anyFolder())
      return 0;
    if (!has(ZPFM_CAP_LAUNCH))
      return 2;
    if (p.focus < 0)
      return 16;
    // As upstream, Edit is offered in a read-only archive too, which says
    // "Read-only" after the edit.
    return p.focusFolder ? 17 : current();
  }
  if (is("IDM_COPY_TO") || is("IDM_MOVE_TO")) {
    if (p.volumes() || !p.smart || !has(ZPFM_CAP_TRANSFER))
      return 11;
    if (p.fs())
      return 0;
    if (is("IDM_COPY_TO"))
      return current();
    if (const int64_t r = writes(ZPF_OPERATION_MUTATION_DELETE))
      return r;
    // A nested archive changes only its own copy until it is left: the engine
    // refuses a move out of it.
    return p.folder->OpenIdentity && !p.folder->OpenIdentity->member.empty() ? 18 : 0;
  }
  if (is("IDM_RENAME") || is("IDM_DELETE") || is("IDM_CREATE_FOLDER") || is("IDM_CREATE_FILE")) {
    if (is("IDM_DELETE") && !p.operated)
      return 16;
    // As upstream's RenameFile, the focused item, whatever else is selected;
    // with none focused (a listing focuses its first row, as 7zFM's, so only a
    // panel with no rows has none), the one operated item.
    if (is("IDM_RENAME") && p.focus < 0 && p.operated != 1)
      return p.operated ? 7 : 16;
    // On ".." upstream's RenameFile does nothing.
    if (is("IDM_RENAME") && p.dotsFocused)
      return 16;
    if (p.volumes())
      return 4;
    if (!has(ZPFM_CAP_MUTATE))
      return 2;
    if (p.fs())
      return 0;
    if (!p.archive() || is("IDM_CREATE_FILE"))
      return 12;
    return writes(is("IDM_RENAME")          ? ZPF_OPERATION_MUTATION_RENAME
                  : is("IDM_CREATE_FOLDER") ? ZPF_OPERATION_MUTATION_CREATE_FOLDER
                                            : ZPF_OPERATION_MUTATION_DELETE);
  }
  if (is("IDM_COMMENT")) {
    // On disk the folder's descript.ion (zpf_mutate_comment_set), in an
    // archive its items' comments; Volumes keep none.
    if (!p.fs() && !p.archive())
      return 12;
    // As upstream's ChangeComment, the focused item (or, with none, the one
    // operated item, as Rename).
    if (p.focus < 0 && p.operated != 1)
      return p.operated ? 7 : 16;
    // On ".." upstream's ChangeComment does nothing.
    if (p.dotsFocused)
      return 16;
    if (p.fs()) {
      // As upstream's SetProperty, an item of Flat View in a subfolder has no
      // comment to set: its name is its path below the folder.
      const int64_t item = p.focus >= 0 ? p.focus : p.operatedItems().at(0);
      ZpfmProp prop = {};
      std::string text;
      const int64_t r = zpf_item_prop(p.folder, item, ZPFM_ITEM_PROP_NAME, &prop, text);
      if (r != ZPFM_OK || prop.kind != ZPFM_KIND_STR)
        throw r ? r : int64_t(ZPFM_ERR_INTERNAL);
      if (std::strchr(prop.v.str, '/'))
        return 12;
      return has(ZPFM_CAP_MUTATE) ? 0 : 2;
    }
    return writes(ZPF_OPERATION_MUTATION_COMMENT);
  }
  if (is("IDM_LINK"))
    return p.fs() ? 0 : 19;
  if (is("IDM_SPLIT") || is("IDM_COMBINE"))
    return 0;
  if (is("IDM_PROPERTIES"))
    return has(ZPFM_CAP_PROPERTIES) ? 0 : 2;
  if (is("IDM_DIFF"))
    return has(ZPFM_CAP_LAUNCH) ? current() : 2;
  if ((id >= 101 && id <= 108) || (id >= 120 && id <= 122) || is("kMenuCmdID_Toolbar_Test")) {
    if (p.volumes() || !p.smart || !has(ZPFM_CAP_VERIFY))
      return 13;
    return current();
  }
  if (is("ZPF_CHECKSUM_TEST")) {
    if (!p.fs())
      return 19;
    return !p.operated ? 16 : has(ZPFM_CAP_VERIFY) ? 0 : 2;
  }
  if (is("kMenuCmdID_Toolbar_Extract")) {
    // Upstream's Extract: in an archive's view the items (every item when none
    // is selected), on disk the selected files, never a folder; no list of
    // extensions (that is the 7-Zip submenu's).
    if (!has(ZPFM_CAP_TRANSFER))
      return 2;
    if (p.archive())
      return p.smart ? current() : 16;
    if (!p.fs())
      return 19;
    return !p.operated ? 16 : p.anyFolder() ? 17 : 0;
  }
  if (is("kMenuCmdID_Toolbar_Add")) {
    if (!p.fs())
      return 12;
    return !p.operated ? 16 : has(ZPFM_CAP_TRANSFER) ? 0 : 2;
  }
  if (is("IDM_EDIT_CUT") || is("IDM_EDIT_COPY")) {
    if (p.volumes() || !has(ZPFM_CAP_TRANSFER))
      return 11;
    if (!p.operated)
      return 16;
    if (p.fs())
      return 0;
    if (is("IDM_EDIT_COPY"))
      return current();
    if (const int64_t r = writes(ZPF_OPERATION_MUTATION_DELETE))
      return r;
    return p.folder->OpenIdentity && !p.folder->OpenIdentity->member.empty() ? 18 : 0;
  }
  if (is("IDM_EDIT_PASTE")) {
    if (!(flags & ZPFM_CMD_CLIPBOARD_FILES))
      return 20;
    if (p.volumes() || !has(ZPFM_CAP_TRANSFER))
      return 11;
    return p.fs() ? 0 : writes(ZPF_OPERATION_MUTATION_ADD);
  }
  return 0;
}
struct LayoutRow {
  const char *kind, *symbol, *label, *hint;
  bool checked;
};
const LayoutRow layoutRows[] = {
#include "../../specs/menu_layout.inc"
};
const ZpfKeyRow keyRows[] = {
#include "../../specs/key_layout.inc"
};
const ZpfMenuOwnRow ownRows[] = {
#include "../../specs/menu_own.inc"
};
// The context menu's rows (zpf_context_layout_row), from the File menu's: a
// fixed table, laid out once without allocating, so the menu's rows never
// fail for memory. Room for the 7-Zip row, every File row and Tree view's three.
struct ContextRows {
  ZpfContextRow row[sizeof(layoutRows) / sizeof(layoutRows[0]) + 4];
  int64_t count = 0;
};
const ContextRows &contextRows() {
  static const ContextRows rows = [] {
    ContextRows made{};
    const auto add = [&](const char *kind, const char *symbol, int64_t tree) {
      made.row[made.count++] = {kind, symbol, tree};
    };
    add("sevenzip", "", 0);
    int depth = 0;
    bool file = false;
    for (const auto &row : layoutRows) {
      if (!std::strcmp(row.kind, "end")) {
        --depth;
        continue;
      }
      const bool popup = !std::strcmp(row.kind, "popup");
      if (depth == 0)
        file = popup && !std::strcmp(row.symbol, "IDM_FILE");
      else if (file && depth == 1 && std::strcmp(row.symbol, "IDCLOSE"))
        add(row.kind, !std::strcmp(row.kind, "separator") ? "" : row.symbol, 0);
      if (popup)
        ++depth;
    }
    while (!std::strcmp(made.row[made.count - 1].kind, "separator"))
      --made.count;
    add("separator", "", 1);
    add("item", "ZPF_TREE_EXPAND_ALL", 1);
    add("item", "ZPF_TREE_COLLAPSE_ALL", 1);
    return made;
  }();
  return rows;
}
// Upstream's g_ArchiveButtons and g_StandardButtons (App.cpp), their words
// its IDS_ADD to IDS_BUTTON_INFO.
const ZpfToolbarRow toolbarRows[] = {{0, "kMenuCmdID_Toolbar_Add", ZPF_TEXT("Add")},
                                     {0, "kMenuCmdID_Toolbar_Extract", ZPF_TEXT("Extract")},
                                     {0, "kMenuCmdID_Toolbar_Test", ZPF_TEXT("Test")},
                                     {1, "IDM_COPY_TO", ZPF_TEXT("Copy")},
                                     {1, "IDM_MOVE_TO", ZPF_TEXT("Move")},
                                     {1, "IDM_DELETE", ZPF_TEXT("Delete")},
                                     {1, "IDM_PROPERTIES", ZPF_TEXT("Info")}};
// The CRC menus' methods (resource.rc; ContextMenu.cpp g_HashCommands).
const char *const hashMethods[][2] = {{"CRC32", "CRC-32"},
                                      {"CRC64", "CRC-64"},
                                      {"XXH64", "XXH64"},
                                      {"MD5", "MD5"},
                                      {"SHA1", "SHA-1"},
                                      {"SHA256", "SHA-256"},
                                      {"SHA384", "SHA-384"},
                                      {"SHA512", "SHA-512"},
                                      {"SHA3-256", "SHA3-256"},
                                      {"BLAKE2sp", "BLAKE2sp"},
                                      {"*", "*"}};
// Upstream's kExtractExcludeExtensions (ContextMenu.cpp): names the 7-Zip
// submenu does not offer to extract.
const char *const excludedExtensions[] = {
    "3gp",  "aac",  "ans",    "ape", "asc", "asm",  "asp",    "aspx",   "avi",      "awk", "bas",  "bat",
    "bmp",  "c",    "cs",     "cls", "clw", "cmd",  "cpp",    "csproj", "css",      "ctl", "cxx",  "def",
    "dep",  "dlg",  "dsp",    "dsw", "eps", "f",    "f77",    "f90",    "f95",      "fla", "flac", "frm",
    "gif",  "h",    "hpp",    "hta", "htm", "html", "hxx",    "ico",    "idl",      "inc", "ini",  "inl",
    "java", "jpeg", "jpg",    "js",  "la",  "lnk",  "log",    "mak",    "manifest", "wmv", "mov",  "mp3",
    "mp4",  "mpe",  "mpeg",   "mpg", "m4a", "ofr",  "ogg",    "pac",    "pas",      "pdf", "php",  "php3",
    "php4", "php5", "phptml", "pl",  "pm",  "png",  "ps",     "py",     "pyo",      "ra",  "rb",   "rc",
    "reg",  "rka",  "rm",     "rtf", "sed", "sh",   "shn",    "shtml",  "sln",      "sql", "srt",  "swa",
    "tcl",  "tex",  "tiff",   "tta", "txt", "vb",   "vcproj", "vbs",    "mkv",      "wav", "webm", "wma",
    "wv",   "xml",  "xsd",    "xsl", "xslt"};
std::string leafOf(const std::string &name) {
  const auto slash = name.rfind('/');
  return slash == std::string::npos ? name : name.substr(slash + 1);
}
// As upstream's FindExt: an extension of 1 to 32 characters, ASCII case
// ignored.
bool excluded(const std::string &name) {
  const auto leaf = leafOf(name);
  const auto dot = leaf.rfind('.');
  if (dot == std::string::npos || leaf.size() - dot - 1 == 0 || leaf.size() - dot - 1 > 32)
    return false;
  std::string extension = leaf.substr(dot + 1);
  for (auto &c : extension)
    if (c >= 'A' && c <= 'Z')
      c = char(c - 'A' + 'a');
  for (const char *excluded : excludedExtensions)
    if (extension == excluded)
      return true;
  return false;
}
// Upstream's GetQuotedReducedString: a name longer than 64 characters keeps
// its first and last 32, joined by " ... ", in quotes. A toolkit doubles '&'
// for its mnemonics itself.
std::string quotedReduced(const std::string &name) {
  return "\"" + zpf::reduced(name, 64, 32) + "\"";
}
// A core name (ZPFM_TEXT_RESULT convention) for the naming functions.
template <class Fill> std::string named(Fill fill) {
  const int64_t length = fill(nullptr, 0);
  if (length < 0)
    throw length;
  std::string out(size_t(length) + 1, '\0');
  if (fill(&out[0], length + 1) != length)
    throw int64_t(ZPFM_ERR_NO_MEM);
  out.resize(size_t(length));
  return out;
}
std::string folderText(ZpfmFolder *folder, int64_t prop) {
  std::string text(256, '\0');
  ZpfmProp p = {};
  int64_t r = zpfm_folder_get_prop(folder, prop, &p, &text[0], (int64_t)text.size());
  if (r > 0) {
    text.resize(size_t(r));
    r = zpfm_folder_get_prop(folder, prop, &p, &text[0], r);
  }
  if (r != ZPFM_OK || p.kind != ZPFM_KIND_STR)
    throw r ? r : int64_t(ZPFM_ERR_INTERNAL);
  return p.v.str;
}
bool sameIgnoringCase(const std::string &a, const std::string &b) {
  return zpf::wide(a).IsEqualTo_NoCase(zpf::wide(b));
}
} // namespace
struct ZpfSevenZipMenu {
  struct Item {
    int64_t command, level;
    std::string argument, label;
    bool outside;
  };
  std::vector<Item> items;
};
struct ZpfContextSource {
  ZpfmFolder *folder;
  std::string path;
  std::vector<std::string> names; // sorted
};
namespace {
// The names of the folder's operated items, sorted, read as folderText reads
// the folder's.
std::vector<std::string> operatedNames(ZpfmFolder *folder) {
  Panel p{folder};
  p.read();
  std::vector<std::string> names;
  for (const int64_t item : p.operatedItems()) {
    std::string text(256, '\0');
    ZpfmProp v = {};
    int64_t r =
        zpfm_folder_get_item_prop(folder, item, ZPFM_ITEM_PROP_NAME, &v, &text[0], int64_t(text.size()));
    if (r > 0) {
      text.resize(size_t(r));
      r = zpfm_folder_get_item_prop(folder, item, ZPFM_ITEM_PROP_NAME, &v, &text[0], r);
    }
    if (r != ZPFM_OK || v.kind != ZPFM_KIND_STR)
      throw r ? r : int64_t(ZPFM_ERR_INTERNAL);
    names.push_back(v.v.str);
  }
  std::sort(names.begin(), names.end());
  return names;
}
// The 7-Zip page's list (MenuPage.cpp kMenuItems): each row's bit, its words
// and what fills their {0}, or the suffix upstream appends.
struct MenuRow {
  int64_t bit;
  const char *words;
  const char *filler;
  const char *suffix;
};
const MenuRow menuRows[] = {
    {ZPF_CONTEXT_MENU_OPEN, ZPF_TEXT("Open archive"), nullptr, ""},
    {ZPF_CONTEXT_MENU_OPEN_AS, ZPF_TEXT("Open archive"), nullptr, " >"},
    {ZPF_CONTEXT_MENU_EXTRACT, ZPF_TEXT("Extract files..."), nullptr, ""},
    {ZPF_CONTEXT_MENU_EXTRACT_HERE, ZPF_TEXT("Extract Here"), nullptr, ""},
    {ZPF_CONTEXT_MENU_EXTRACT_TO, ZPF_TEXT("Extract to {0}"), ZPF_TEXT("<Folder>"), ""},
    {ZPF_CONTEXT_MENU_TEST, ZPF_TEXT("Test archive"), nullptr, ""},
    {ZPF_CONTEXT_MENU_COMPRESS, ZPF_TEXT("Add to archive..."), nullptr, ""},
    {ZPF_CONTEXT_MENU_COMPRESS_TO_7Z, ZPF_TEXT("Add to {0}"), ZPF_TEXT("<Archive>"), ".7z"},
    {ZPF_CONTEXT_MENU_COMPRESS_TO_ZIP, ZPF_TEXT("Add to {0}"), ZPF_TEXT("<Archive>"), ".zip"},
    {ZPF_CONTEXT_MENU_COMPRESS_EMAIL, ZPF_TEXT("Compress and email..."), nullptr, ""},
    {ZPF_CONTEXT_MENU_COMPRESS_TO_7Z_EMAIL, ZPF_TEXT("Compress to {0} and email"), ZPF_TEXT("<Archive>"),
     ".7z"},
    {ZPF_CONTEXT_MENU_COMPRESS_TO_ZIP_EMAIL, ZPF_TEXT("Compress to {0} and email"), ZPF_TEXT("<Archive>"),
     ".zip"},
    {ZPF_CONTEXT_MENU_CRC, "CRC SHA", nullptr, " >"},
    {ZPF_CONTEXT_MENU_CRC_CASCADED, "7-Zip > CRC SHA", nullptr, " >"},
};
void composeMenu(ZpfmFolder *folder, const zpf::Text &t, ZpfSevenZipMenu &menu, int64_t &reason,
                 int64_t flags, int64_t mode) {
  Panel p{folder};
  p.read();
  const auto on = [flags](int64_t bit) {
    return (flags & bit) != 0;
  };
  // Upstream's CRC submenu: shown for either of its rows, in the 7-Zip
  // submenu only when that is cascaded and asked for there.
  const bool crc = on(ZPF_CONTEXT_MENU_CRC) || on(ZPF_CONTEXT_MENU_CRC_CASCADED);
  const bool crcOutside = !((mode & ZPF_SEVENZIP_CASCADED) && on(ZPF_CONTEXT_MENU_CRC_CASCADED));
  const auto add = [&](int64_t command, std::string label, std::string argument = std::string(),
                       int64_t level = 0, bool outside = false) {
    menu.items.push_back({command, level, std::move(argument), std::move(label), outside});
  };
  const auto filled = [&](const char *source, const std::string &value) {
    auto text = t(source);
    const auto at = text.find("{0}");
    if (at != std::string::npos)
      text.replace(at, 3, value);
    return text;
  };
  if (!p.fs() && !p.archive()) {
    reason = 19;
    return;
  }
  if (!has(ZPFM_CAP_VERIFY) || !has(ZPFM_CAP_TRANSFER)) {
    reason = 2;
    return;
  }
  if (!p.operated) {
    reason = 16;
    return;
  }
  if ((reason = p.archive() ? p.archiveCurrent() : 0))
    return;
  const auto hashes = [&](bool files) {
    if (!crc)
      return;
    add(ZPF_SEVENZIP_CRC, "CRC SHA", std::string(), 0, crcOutside);
    for (const auto &method : hashMethods)
      add(ZPF_SEVENZIP_HASH, method[1], method[0], 1, crcOutside);
    if (files)
      add(ZPF_SEVENZIP_SEPARATOR, std::string(), std::string(), 1, crcOutside);
  };
  const std::string path = folderText(folder, ZPFM_FOLDER_PROP_PATH);
  if (p.archive()) {
    const auto name = named([&](char *out, int64_t capacity) {
      return zpf_extract_folder_name(leafOf(path).c_str(), out, capacity);
    });
    if (on(ZPF_CONTEXT_MENU_EXTRACT))
      add(ZPF_SEVENZIP_EXTRACT, t(ZPF_TEXT("Extract files...")));
    if (on(ZPF_CONTEXT_MENU_EXTRACT_HERE))
      add(ZPF_SEVENZIP_EXTRACT_HERE, t(ZPF_TEXT("Extract Here")));
    if (on(ZPF_CONTEXT_MENU_EXTRACT_TO))
      add(ZPF_SEVENZIP_EXTRACT_TO, filled(ZPF_TEXT("Extract to {0}"), quotedReduced(name + "/")));
    if (on(ZPF_CONTEXT_MENU_TEST))
      add(ZPF_SEVENZIP_TEST, t(ZPF_TEXT("Test archive")));
    hashes(false);
    return;
  }
  std::vector<std::string> names;
  std::string text;
  for (const int64_t item : p.operatedItems()) {
    ZpfmProp prop = {};
    const int64_t r = zpf_item_prop(folder, item, ZPFM_ITEM_PROP_NAME, &prop, text);
    if (r != ZPFM_OK || prop.kind != ZPFM_KIND_STR)
      throw r ? r : int64_t(ZPFM_ERR_INTERNAL);
    names.push_back(prop.v.str);
  }
  std::vector<std::string> paths;
  for (const auto &name : names)
    paths.push_back(path + (path.size() > 1 ? "/" : "") + name);
  // A link to a folder is a folder here, as 7zFM takes a directory link (its
  // attributes say directory): folder entries only. Each selected link is
  // followed once, as upstream's Find looks at each item.
  const auto linkedFolder = [](const std::string &item) {
    struct stat st{};
    return !zpf::os::lstat(item.c_str(), &st) && S_ISLNK(st.st_mode) && !zpf::os::stat(item.c_str(), &st) &&
           S_ISDIR(st.st_mode);
  };
  const bool folders = p.anyFolder() || (p.fs() && std::any_of(paths.begin(), paths.end(), linkedFolder));
  std::vector<const char *> items;
  for (const auto &item : paths)
    items.push_back(item.c_str());
  const auto archiveName = [&](int64_t hash) {
    return named([&](char *out, int64_t capacity) {
      return zpf_archive_default_name(items.data(), (int64_t)items.size(), hash, out, capacity);
    });
  };
  bool noneExcluded = true;
  for (const auto &name : names)
    noneExcluded = noneExcluded && !excluded(name);
  if (names.size() == 1 && !folders && noneExcluded) {
    const bool open = on(ZPF_CONTEXT_MENU_OPEN);
    if (open)
      add(ZPF_SEVENZIP_OPEN, t(ZPF_TEXT("Open archive")));
    if (on(ZPF_CONTEXT_MENU_OPEN_AS)) {
      add(ZPF_SEVENZIP_OPEN_AS, t(ZPF_TEXT("Open archive")));
      // Without its own row, Open archive starts the parsers' submenu.
      if (!open)
        add(ZPF_SEVENZIP_OPEN, t(ZPF_TEXT("Open archive")), std::string(), 1);
      for (const char *type : {"*", "#", "#:e", "7z", "zip", "cab", "rar"})
        add(ZPF_SEVENZIP_OPEN_AS, type, type, 1);
    }
  }
  // Upstream's extended verbs (Shift) offer extraction whatever the names;
  // a folder still leaves it out.
  if (!folders && (noneExcluded || (mode & ZPF_SEVENZIP_EXTENDED))) {
    const std::string folderName = names.size() == 1 ? named([&](char *out, int64_t capacity) {
      return zpf_extract_folder_name(leafOf(names.front()).c_str(), out, capacity);
    })
                                                     : std::string("*");
    if (on(ZPF_CONTEXT_MENU_EXTRACT))
      add(ZPF_SEVENZIP_EXTRACT, t(ZPF_TEXT("Extract files...")));
    if (on(ZPF_CONTEXT_MENU_EXTRACT_HERE))
      add(ZPF_SEVENZIP_EXTRACT_HERE, t(ZPF_TEXT("Extract Here")));
    if (on(ZPF_CONTEXT_MENU_EXTRACT_TO))
      add(ZPF_SEVENZIP_EXTRACT_TO, filled(ZPF_TEXT("Extract to {0}"), quotedReduced(folderName + "/")));
    if (on(ZPF_CONTEXT_MENU_TEST))
      add(ZPF_SEVENZIP_TEST, t(ZPF_TEXT("Test archive")));
  }
  const std::string base = archiveName(0);
  if (on(ZPF_CONTEXT_MENU_COMPRESS))
    add(ZPF_SEVENZIP_ADD, t(ZPF_TEXT("Add to archive...")));
  if (on(ZPF_CONTEXT_MENU_COMPRESS_EMAIL))
    add(ZPF_SEVENZIP_EMAIL, t(ZPF_TEXT("Compress and email...")));
  for (const char *format : {"7z", "zip"}) {
    const std::string archive = base + "." + format;
    const bool zip = format[0] == 'z';
    if (on(zip ? ZPF_CONTEXT_MENU_COMPRESS_TO_ZIP : ZPF_CONTEXT_MENU_COMPRESS_TO_7Z) &&
        !sameIgnoringCase(archive, leafOf(names.front())))
      add(ZPF_SEVENZIP_ADD_TO, filled(ZPF_TEXT("Add to {0}"), quotedReduced(archive)), format);
    if (on(zip ? ZPF_CONTEXT_MENU_COMPRESS_TO_ZIP_EMAIL : ZPF_CONTEXT_MENU_COMPRESS_TO_7Z_EMAIL))
      add(ZPF_SEVENZIP_EMAIL_TO, filled(ZPF_TEXT("Compress to {0} and email"), quotedReduced(archive)),
          format);
  }
  if (!crc)
    return;
  hashes(true);
  add(ZPF_SEVENZIP_GENERATE, "SHA-256 -> " + archiveName(1) + ".sha256", std::string(), 1, crcOutside);
  add(ZPF_SEVENZIP_CHECKSUM_TEST, t(ZPF_TEXT("Test archive")) + " : " + t(ZPF_TEXT("Checksum")),
      std::string(), 1, crcOutside);
}
// The gate of a registry or extra symbol; INVALID_ARG for any other.
int64_t gateOf(const char *symbol, Panel &p, int64_t flags, int64_t &reason, int64_t &detail) {
  for (const auto &e : entries)
    if (!std::strcmp(e.symbol, symbol) && e.kind != 2) {
      reason = gate(e.symbol, e.id, e.kind, e.rules, p, flags, detail);
      return ZPFM_OK;
    }
  for (const char *extra : extraCommands)
    if (!std::strcmp(extra, symbol)) {
      reason = gate(extra, -1, 0, 0, p, flags, detail);
      return ZPFM_OK;
    }
  return ZPFM_ERR_INVALID_ARG;
}
} // namespace
extern "C" {
int64_t zpfm_command_count(void) {
  return sizeof(entries) / sizeof(entries[0]);
}
int64_t zpfm_command_get(int64_t index, ZpfmCommand *out) {
  if (!out || index < 0 || index >= zpfm_command_count())
    return ZPFM_ERR_INVALID_ARG;
  const Entry &e = entries[index];
  *out = {e.id, e.symbol, e.label, e.kind};
  return ZPFM_OK;
}
// The folder's state cannot be read (out of memory): the command stays
// disabled (reason 2) and the result says why.
// The ZPFM_CMD_* facts a frontend may give (zpfm.h); bits 4 and 5 are unused.
constexpr int64_t kFlags = ZPFM_CMD_WIRED | ZPFM_CMD_HASH_FOLDER | ZPFM_CMD_ALT_SUPPORTED |
                           ZPFM_CMD_DIFF_CONFIGURED | ZPFM_CMD_CLIPBOARD_FILES;
int64_t zpfm_command_state(int64_t index, ZpfmFolder *folder, int64_t flags, int64_t *reason) {
  return zpf::entry([&]() -> int64_t {
    ZpfCtxUse use(folder);
    if (!reason)
      return ZPFM_ERR_INVALID_ARG;
    *reason = 2; // fail closed even when arguments are invalid
    if (index < 0 || index >= zpfm_command_count() || flags < 0 || (flags & ~kFlags))
      return ZPFM_ERR_INVALID_ARG;
    const Entry &e = entries[index];
    int64_t detail = 0;
    Panel p{folder};
    *reason = gate(e.symbol, e.id, e.kind, e.rules, p, flags, detail);
    return ZPFM_OK;
  });
}
int64_t zpf_command_gate(const char *symbol, ZpfmFolder *folder, int64_t flags, int64_t *reason,
                         int64_t *detail) {
  return zpf::entry([&]() -> int64_t {
    ZpfCtxUse use(folder);
    if (detail)
      *detail = 0;
    if (!reason || !detail)
      return ZPFM_ERR_INVALID_ARG;
    *reason = 2;
    if (!symbol || flags < 0 || (flags & ~kFlags))
      return ZPFM_ERR_INVALID_ARG;
    Panel p{folder};
    return gateOf(symbol, p, flags, *reason, *detail);
  });
}
int64_t zpf_command_gates(ZpfmFolder *folder, int64_t count, const char *const *symbols, const int64_t *flags,
                          int64_t *results, int64_t *reasons, int64_t *details) {
  return zpf::entry([&]() -> int64_t {
    ZpfCtxUse use(folder);
    if (count < 0 || (count && (!symbols || !flags || !results || !reasons || !details)))
      return ZPFM_ERR_INVALID_ARG;
    for (int64_t i = 0; i < count; ++i) {
      results[i] = ZPFM_ERR_INVALID_ARG;
      reasons[i] = 2;
      details[i] = 0;
    }
    Panel p{folder};
    for (int64_t i = 0; i < count; ++i) {
      if (!symbols[i] || flags[i] < 0 || (flags[i] & ~kFlags))
        continue;
      try {
        results[i] = gateOf(symbols[i], p, flags[i], reasons[i], details[i]);
      } catch (int64_t r) {
        // Out of memory ends the call; another failure is this command's.
        if (r == ZPFM_ERR_NO_MEM)
          throw;
        results[i] = r;
        reasons[i] = 2;
        details[i] = 0;
      }
    }
    return ZPFM_OK;
  });
}
int64_t zpf_command_refusal_text(const char *symbol, int64_t reason, int64_t detail, ZpfTextLookup lookup,
                                 void *user, char *out, int64_t capacity) {
  return zpf::entry([&]() -> int64_t {
    if (!symbol || reason < 0 || capacity < 0 || (!out && capacity))
      return ZPFM_ERR_INVALID_ARG;
    const auto is = [&](const char *name) {
      return !std::strcmp(symbol, name);
    };
    // Upstream's keys for a change say why the folder takes none
    // (CheckBeforeUpdate: the operation's title, then why), and do nothing
    // when nothing is selected or focused, as 7zFM's commands then do.
    const char *title = is("IDM_RENAME")          ? ZPF_TEXT("Error Renaming File or Folder")
                        : is("IDM_DELETE")        ? ZPF_TEXT("Error Deleting File or Folder")
                        : is("IDM_CREATE_FOLDER") ? ZPF_TEXT("Error Creating Folder")
                        : is("IDM_CREATE_FILE")   ? ZPF_TEXT("Error Creating File")
                        : is("IDM_COMMENT")       ? ZPF_TEXT("Comment")
                        : is("IDM_MOVE_TO")       ? ZPF_TEXT("Move")
                                                  : nullptr;
    // In a checksum file's view upstream's Open, Create Folder, Create File
    // and Comment return at once (IsHashFolder); its Move asks the folder.
    const bool said = (title || is("IDM_OPEN")) && reason != 0 && reason != 1 && reason != 3 && reason != 7 &&
                      reason != 11 && reason != 16 && reason != 17 && (reason != 5 || is("IDM_MOVE_TO"));
    if (!said)
      return zpf::copyText(std::string(), out, capacity);
    std::string why(256, '\0');
    for (;;) {
      const int64_t n = zpf_command_gate_text(reason, detail, lookup, user, why.data(), int64_t(why.size()));
      if (n < 0)
        return n;
      if (size_t(n) <= why.size()) {
        why.resize(size_t(n) - 1);
        break;
      }
      why.assign(size_t(n), '\0');
    }
    const zpf::Text t{lookup, user};
    // Open says the reason alone, as 7zFM's failed open says its error.
    return zpf::copyText(title ? t(title) + "\n" + why : why, out, capacity);
  });
}
int64_t zpf_hash_method(int64_t index, const char **method, const char **label) {
  if (method)
    *method = nullptr;
  if (label)
    *label = nullptr;
  if (!method || !label || index < 0)
    return ZPFM_ERR_INVALID_ARG;
  if (index >= int64_t(sizeof(hashMethods) / sizeof(hashMethods[0])))
    return ZPFM_ERR_NOT_FOUND;
  *method = hashMethods[index][0];
  *label = hashMethods[index][1];
  return ZPFM_OK;
}
int64_t zpf_context_menu_row(int64_t index, int64_t *bit, ZpfTextLookup lookup, void *user, char *out,
                             int64_t capacity) {
  return zpf::entry([&]() -> int64_t {
    if (bit)
      *bit = 0;
    if (!bit || index < 0 || capacity < 0 || (!out && capacity))
      return ZPFM_ERR_INVALID_ARG;
    if (index >= int64_t(sizeof(menuRows) / sizeof(menuRows[0])))
      return ZPFM_ERR_NOT_FOUND;
    const MenuRow &row = menuRows[index];
    const zpf::Text t{lookup, user};
    *bit = row.bit;
    // The CRC rows' words are upstream's literals, as its page writes them.
    std::string text = row.bit == ZPF_CONTEXT_MENU_CRC || row.bit == ZPF_CONTEXT_MENU_CRC_CASCADED
                           ? std::string(row.words)
                           : t(row.words);
    if (row.filler) {
      const auto at = text.find("{0}");
      if (at != std::string::npos)
        text.replace(at, 3, t(row.filler) + row.suffix);
    } else
      text += row.suffix;
    return zpf::copyText(text, out, capacity);
  });
}
int64_t zpf_sevenzip_menu(ZpfmFolder *folder, int64_t flags, int64_t mode, ZpfTextLookup lookup, void *user,
                          ZpfSevenZipMenu **out, int64_t *reason) {
  return zpf::entry([&]() -> int64_t {
    ZpfCtxUse use(folder);
    if (out)
      *out = nullptr;
    if (reason)
      *reason = 0;
    if (!folder || !out || !reason || mode < 0 || (mode & ~(ZPF_SEVENZIP_CASCADED | ZPF_SEVENZIP_EXTENDED)))
      return ZPFM_ERR_INVALID_ARG;
    std::unique_ptr<ZpfSevenZipMenu> menu(new ZpfSevenZipMenu);
    composeMenu(folder, zpf::Text{lookup, user}, *menu, *reason, flags, mode);
    *out = menu.release();
    return ZPFM_OK;
  });
}
int64_t zpf_sevenzip_menu_count(const ZpfSevenZipMenu *menu) {
  return menu ? int64_t(menu->items.size()) : ZPFM_ERR_INVALID_ARG;
}
int64_t zpf_sevenzip_menu_entry(const ZpfSevenZipMenu *menu, int64_t index, ZpfSevenZipEntry *out) {
  if (!menu || !out || index < 0 || index >= int64_t(menu->items.size()))
    return ZPFM_ERR_INVALID_ARG;
  const auto &item = menu->items[size_t(index)];
  *out = {item.command, item.level, item.argument.c_str(), item.label.c_str(), item.outside ? 1 : 0};
  return ZPFM_OK;
}
void zpf_sevenzip_menu_free(ZpfSevenZipMenu *menu) {
  delete menu;
}
int64_t zpf_menu_layout_count(void) {
  return int64_t(sizeof(layoutRows) / sizeof(layoutRows[0]));
}
int64_t zpf_menu_layout_row(int64_t index, ZpfMenuRow *out) {
  if (!out || index < 0 || index >= zpf_menu_layout_count())
    return ZPFM_ERR_INVALID_ARG;
  const auto &row = layoutRows[index];
  *out = {row.kind, row.symbol, row.label, row.hint, row.checked ? 1 : 0};
  return ZPFM_OK;
}
int64_t zpf_key_layout_count(void) {
  return int64_t(sizeof(keyRows) / sizeof(keyRows[0]));
}
int64_t zpf_key_layout_row(int64_t index, ZpfKeyRow *out) {
  if (!out || index < 0 || index >= zpf_key_layout_count())
    return ZPFM_ERR_INVALID_ARG;
  *out = keyRows[index];
  return ZPFM_OK;
}
int64_t zpf_toolbar_layout_count(void) {
  return int64_t(sizeof(toolbarRows) / sizeof(toolbarRows[0]));
}
int64_t zpf_toolbar_layout_row(int64_t index, ZpfToolbarRow *out) {
  if (!out || index < 0 || index >= zpf_toolbar_layout_count())
    return ZPFM_ERR_INVALID_ARG;
  *out = toolbarRows[index];
  return ZPFM_OK;
}
int64_t zpf_menu_own_count(void) {
  return int64_t(sizeof(ownRows) / sizeof(ownRows[0]));
}
int64_t zpf_menu_own_row(int64_t index, ZpfMenuOwnRow *out) {
  if (!out || index < 0 || index >= zpf_menu_own_count())
    return ZPFM_ERR_INVALID_ARG;
  *out = ownRows[index];
  return ZPFM_OK;
}
int64_t zpf_context_layout_count(void) {
  return contextRows().count;
}
int64_t zpf_context_layout_row(int64_t index, ZpfContextRow *out) {
  const auto &rows = contextRows();
  if (!out || index < 0 || index >= rows.count)
    return ZPFM_ERR_INVALID_ARG;
  *out = rows.row[index];
  return ZPFM_OK;
}
int64_t zpf_context_source(ZpfmFolder *folder, const char *const *names, int64_t count,
                           ZpfContextSource **out) {
  return zpf::entry([&]() -> int64_t {
    ZpfCtxUse use(folder);
    if (out)
      *out = nullptr;
    if (!folder || !out || count < 0 || (count && !names))
      return ZPFM_ERR_INVALID_ARG;
    for (int64_t i = 0; i < count; ++i)
      if (!names[i])
        return ZPFM_ERR_INVALID_ARG;
    std::unique_ptr<ZpfContextSource> source(
        new ZpfContextSource{folder, folderText(folder, ZPFM_FOLDER_PROP_PATH), {}});
    if (names) {
      source->names.assign(names, names + count);
      std::sort(source->names.begin(), source->names.end());
    } else
      source->names = operatedNames(folder);
    *out = source.release();
    return ZPFM_OK;
  });
}
int64_t zpf_context_source_check(const ZpfContextSource *source, ZpfmFolder *folder) {
  return zpf::entry([&]() -> int64_t {
    ZpfCtxUse use(folder);
    if (!source)
      return ZPFM_ERR_INVALID_ARG;
    if (folder != source->folder || folderText(folder, ZPFM_FOLDER_PROP_PATH) != source->path ||
        operatedNames(folder) != source->names)
      return ZPFM_ERR_CHANGED;
    Panel p{folder};
    p.read();
    return p.archive() && p.archiveCurrent() ? ZPFM_ERR_CHANGED : ZPFM_OK;
  });
}
int64_t zpf_context_source_text(ZpfTextLookup lookup, void *user, char *out, int64_t capacity) {
  return zpf::text_entry(out, capacity, [&] {
    return zpf::Text{lookup,
                     user}(ZPF_TEXT("The folder or the selection changed. Open the context menu again."));
  });
}
void zpf_context_source_free(ZpfContextSource *source) {
  delete source;
}
}
