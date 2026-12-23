#include <QtCore/qglobal.h>
/* column_spec.cpp — legacy 26.02 profiles and stable column identities.
 *
 * FS/7z/Tar captions and order are byte-derived from the Wine captures.
 * Widths are the upstream first-run rule: Name=160,
 * every other visible column=100. Unsupported v0 values remain visible, dead and
 * explained in injectable ABI tests. Production schemas/values come from metadata.
 */
#include "column_spec.h"

#include <stddef.h>
#include <string.h>

#include "zpfm.h"
#include "metadata/zpfm_metadata.h"

#define LIVE(t, k, p, f) {t, k, p, NULL, (f) ? 160 : 100, (f) ? ZPF_COL_FLAG_NAME : 0}
#define GAP(t, g) {t, "", -1, g, 100, ZPF_COL_FLAG_ABSENT}

/* Historical 26.02 screenshot and Wine capture fs_a state 0. The screenshot's
 * visually trailing blank area is not a captured header section; the native list has 7. */
static const ZpfColumn kVolumeCols[] = {
    LIVE(QT_TRANSLATE_NOOP("7zpfm", "Name"), "NAME", ZPFM_ITEM_PROP_NAME, 1),
};
static const ZpfColumnTable kVolumeTable = {"volumes", kVolumeCols, 1, ""};

static const ZpfColumn kFsCols[] = {
    LIVE(QT_TRANSLATE_NOOP("7zpfm", "Name"), "NAME", ZPFM_ITEM_PROP_NAME, 1),
    LIVE(QT_TRANSLATE_NOOP("7zpfm", "Size"), "SIZE", ZPFM_ITEM_PROP_SIZE, 0),
    LIVE(QT_TRANSLATE_NOOP("7zpfm", "Modified"), "MODIFIED", ZPFM_ITEM_PROP_MTIME, 0),
    LIVE(QT_TRANSLATE_NOOP("7zpfm", "Created"), "CREATED", ZPFM_ITEM_PROP_CTIME, 0),
    GAP(QT_TRANSLATE_NOOP("7zpfm", "Comment"), "Comment"),
    GAP(QT_TRANSLATE_NOOP("7zpfm", "Folders"), "Folders"),
    GAP(QT_TRANSLATE_NOOP("7zpfm", "Files"), "Files"),
};

/* Wine captures ar7z/inside state 0. */
static const ZpfColumn k7zCols[] = {
    LIVE(QT_TRANSLATE_NOOP("7zpfm", "Name"), "NAME", ZPFM_ITEM_PROP_NAME, 1),
    LIVE(QT_TRANSLATE_NOOP("7zpfm", "Size"), "SIZE", ZPFM_ITEM_PROP_SIZE, 0),
    LIVE(QT_TRANSLATE_NOOP("7zpfm", "Packed Size"), "PACKED", ZPFM_ITEM_PROP_PACKED_SIZE, 0),
    LIVE(QT_TRANSLATE_NOOP("7zpfm", "Modified"), "MODIFIED", ZPFM_ITEM_PROP_MTIME, 0),
    LIVE(QT_TRANSLATE_NOOP("7zpfm", "Attributes"), "ATTRS", ZPFM_ITEM_PROP_ATTRS, 0),
    LIVE(QT_TRANSLATE_NOOP("7zpfm", "CRC"), "CRC", ZPFM_ITEM_PROP_CRC, 0),
    GAP(QT_TRANSLATE_NOOP("7zpfm", "Encrypted"), "Encrypted"),
    GAP(QT_TRANSLATE_NOOP("7zpfm", "Method"), "Method"),
    GAP(QT_TRANSLATE_NOOP("7zpfm", "Block"), "Block"),
    GAP(QT_TRANSLATE_NOOP("7zpfm", "Folders"), "Folders"),
    GAP(QT_TRANSLATE_NOOP("7zpfm", "Files"), "Files"),
};

/* Wine capture atar state 0. Mode is intentionally absent rather than mapped to
 * ATTRS: the seam carries a Windows attribute bit word, not Tar's textual mode. */
static const ZpfColumn kTarCols[] = {
    LIVE(QT_TRANSLATE_NOOP("7zpfm", "Name"), "NAME", ZPFM_ITEM_PROP_NAME, 1),
    LIVE(QT_TRANSLATE_NOOP("7zpfm", "Size"), "SIZE", ZPFM_ITEM_PROP_SIZE, 0),
    LIVE(QT_TRANSLATE_NOOP("7zpfm", "Packed Size"), "PACKED", ZPFM_ITEM_PROP_PACKED_SIZE, 0),
    LIVE(QT_TRANSLATE_NOOP("7zpfm", "Modified"), "MODIFIED", ZPFM_ITEM_PROP_MTIME, 0),
    LIVE(QT_TRANSLATE_NOOP("7zpfm", "Created"), "CREATED", ZPFM_ITEM_PROP_CTIME, 0),
    LIVE(QT_TRANSLATE_NOOP("7zpfm", "Accessed"), "ACCESSED", ZPFM_ITEM_PROP_ATIME, 0),
    GAP(QT_TRANSLATE_NOOP("7zpfm", "Mode"), "Mode"),
    GAP(QT_TRANSLATE_NOOP("7zpfm", "User"), "User"),
    GAP(QT_TRANSLATE_NOOP("7zpfm", "Group"), "Group"),
    GAP(QT_TRANSLATE_NOOP("7zpfm", "User ID"), "User-ID"),
    GAP(QT_TRANSLATE_NOOP("7zpfm", "Group ID"), "Group-ID"),
    GAP(QT_TRANSLATE_NOOP("7zpfm", "Symbolic Link"), "Symbolic-Link"),
    GAP(QT_TRANSLATE_NOOP("7zpfm", "Hard Link"), "Hard-Link"),
    GAP(QT_TRANSLATE_NOOP("7zpfm", "Characteristics"), "Characteristics"),
    GAP(QT_TRANSLATE_NOOP("7zpfm", "Comment"), "Comment"),
    GAP(QT_TRANSLATE_NOOP("7zpfm", "Device Major"), "Device-Major"),
    GAP(QT_TRANSLATE_NOOP("7zpfm", "Device Minor"), "Device-Minor"),
    GAP(QT_TRANSLATE_NOOP("7zpfm", "Folders"), "Folders"),
    GAP(QT_TRANSLATE_NOOP("7zpfm", "Files"), "Files"),
};

/* Unknown handler: only columns whose semantics the seam actually defines. The
 * profile name makes the unresolved handler-specific visible set observable. */
static const ZpfColumn kGenericArchiveCols[] = {
    LIVE(QT_TRANSLATE_NOOP("7zpfm", "Name"), "NAME", ZPFM_ITEM_PROP_NAME, 1),
    LIVE(QT_TRANSLATE_NOOP("7zpfm", "Size"), "SIZE", ZPFM_ITEM_PROP_SIZE, 0),
    LIVE(QT_TRANSLATE_NOOP("7zpfm", "Packed Size"), "PACKED", ZPFM_ITEM_PROP_PACKED_SIZE, 0),
    LIVE(QT_TRANSLATE_NOOP("7zpfm", "Modified"), "MODIFIED", ZPFM_ITEM_PROP_MTIME, 0),
    LIVE(QT_TRANSLATE_NOOP("7zpfm", "Created"), "CREATED", ZPFM_ITEM_PROP_CTIME, 0),
    LIVE(QT_TRANSLATE_NOOP("7zpfm", "Accessed"), "ACCESSED", ZPFM_ITEM_PROP_ATIME, 0),
    LIVE(QT_TRANSLATE_NOOP("7zpfm", "Attributes"), "ATTRS", ZPFM_ITEM_PROP_ATTRS, 0),
    LIVE(QT_TRANSLATE_NOOP("7zpfm", "CRC"), "CRC", ZPFM_ITEM_PROP_CRC, 0),
};

#undef LIVE
#undef GAP

static const ZpfColumnTable kFsTable = {"fs", kFsCols, (int)(sizeof(kFsCols) / sizeof(kFsCols[0])),
                                        "Comment:not-in-abi|Folders:not-in-abi|Files:not-in-abi"};
static const ZpfColumnTable k7zRootTable = {
    "7z-root", k7zCols, (int)(sizeof(k7zCols) / sizeof(k7zCols[0])),
    "Encrypted:not-in-abi|Method:not-in-abi|Block:not-in-abi|Folders:not-in-abi|Files:not-in-abi"};
static const ZpfColumnTable k7zInsideTable = {
    "7z-inside", k7zCols, (int)(sizeof(k7zCols) / sizeof(k7zCols[0])),
    "Encrypted:not-in-abi|Method:not-in-abi|Block:not-in-abi|Folders:not-in-abi|Files:not-in-abi"};
static const ZpfColumnTable kTarRootTable = {
    "tar-root", kTarCols, (int)(sizeof(kTarCols) / sizeof(kTarCols[0])),
    "Mode:not-in-abi|User:not-in-abi|Group:not-in-abi|User-ID:not-in-abi|Group-ID:not-in-abi|"
    "Symbolic-Link:not-in-abi|Hard-Link:not-in-abi|Characteristics:not-in-abi|Comment:not-in-abi|"
    "Device-Major:not-in-abi|Device-Minor:not-in-abi|Folders:not-in-abi|Files:not-in-abi"};
static const ZpfColumnTable kGenericArchiveTable = {
    "archive-generic", kGenericArchiveCols,
    (int)(sizeof(kGenericArchiveCols) / sizeof(kGenericArchiveCols[0])), "visible-set:not-in-abi"};

static int ascii_equal_ci(char a, char b) {
  if (a >= 'A' && a <= 'Z')
    a = (char)(a + ('a' - 'A'));
  if (b >= 'A' && b <= 'Z')
    b = (char)(b + ('a' - 'A'));
  return a == b;
}

static int path_has_archive_component(const char *path, const char *suffix) {
  if (!path || !suffix)
    return 0;
  const size_t n = strlen(path), sn = strlen(suffix);
  if (sn == 0 || n < sn)
    return 0;
  for (size_t end = sn; end <= n; end++) {
    if (end != n && path[end] != '/')
      continue;
    size_t start = end - sn;
    size_t i = 0;
    for (; i < sn; i++)
      if (!ascii_equal_ci(path[start + i], suffix[i]))
        break;
    if (i == sn)
      return 1;
  }
  return 0;
}

const ZpfColumnTable *zpf_columns_for_folder(int64_t provider, const char *canonical_path) {
  if (provider == ZPFM_PROVIDER_VOLUMES)
    return &kVolumeTable;
  if (provider == ZPFM_PROVIDER_FS)
    return &kFsTable;
  if (provider != ZPFM_PROVIDER_ARCHIVE_ROOT && provider != ZPFM_PROVIDER_ARCHIVE_INSIDE)
    return NULL;
  if (path_has_archive_component(canonical_path, ".7z"))
    return provider == ZPFM_PROVIDER_ARCHIVE_INSIDE ? &k7zInsideTable : &k7zRootTable;
  if (path_has_archive_component(canonical_path, ".tar") && provider == ZPFM_PROVIDER_ARCHIVE_ROOT)
    return &kTarRootTable;
  return &kGenericArchiveTable;
}

const ZpfColumnTable *zpf_columns_for_provider(int64_t provider) {
  if (provider == ZPFM_PROVIDER_VOLUMES)
    return &kVolumeTable;
  if (provider == ZPFM_PROVIDER_FS)
    return &kFsTable;
  if (provider == ZPFM_PROVIDER_ARCHIVE_ROOT || provider == ZPFM_PROVIDER_ARCHIVE_INSIDE)
    return &kGenericArchiveTable;
  return NULL;
}

const char *zpf_column_gap_reason(int reason) {
  return reason == ZPFM_ERR_NOT_SUPPORTED ? "not-in-abi" : "other-result";
}

int zpf_column_width(const ZpfColumn *col) {
  return col ? col->width : 0;
}

static const ZpfColumn kFsCatalog[] = {
    kFsCols[0],
    kFsCols[1],
    kFsCols[2],
    kFsCols[3],
    {QT_TRANSLATE_NOOP("7zpfm", "Accessed"), "ACCESSED", ZPFM_ITEM_PROP_ATIME, NULL, 100, 0},
    {QT_TRANSLATE_NOOP("7zpfm", "Metadata Changed"), "", -1, "Metadata-Changed", 100, ZPF_COL_FLAG_ABSENT},
    {QT_TRANSLATE_NOOP("7zpfm", "Attributes"), "ATTRS", ZPFM_ITEM_PROP_ATTRS, NULL, 100, 0},
    {QT_TRANSLATE_NOOP("7zpfm", "Packed Size"), "PACKED", ZPFM_ITEM_PROP_PACKED_SIZE, NULL, 100, 0},
    {QT_TRANSLATE_NOOP("7zpfm", "iNode"), "", -1, "iNode", 100, ZPF_COL_FLAG_ABSENT},
    {QT_TRANSLATE_NOOP("7zpfm", "Links"), "", -1, "Links", 100, ZPF_COL_FLAG_ABSENT},
    kFsCols[4],
    kFsCols[5],
    kFsCols[6],
    {QT_TRANSLATE_NOOP("7zpfm", "Link"), "", -1, "Link", 100, ZPF_COL_FLAG_ABSENT},
};
static const ZpfColumnTable kFsCatalogTable = {"fs", kFsCatalog, 14, ""};
const ZpfColumnTable *zpf_column_catalog(const ZpfColumnTable *defaults) {
  return defaults == &kFsTable ? &kFsCatalogTable : defaults;
}
int64_t zpf_column_id(const ZpfColumn *c) {
  if (!c)
    return 0;
  if (c->state_id)
    return c->state_id;
  if (c->prop > 0)
    return c->prop;
  static const char *gaps[] = {"Comment",
                               "Folders",
                               "Files",
                               "Encrypted",
                               "Method",
                               "Block",
                               "Mode",
                               "User",
                               "Group",
                               "User-ID",
                               "Group-ID",
                               "Symbolic-Link",
                               "Hard-Link",
                               "Characteristics",
                               "Device-Major",
                               "Device-Minor",
                               "Metadata-Changed",
                               "iNode",
                               "Links",
                               "Link"};
  for (unsigned i = 0; i < sizeof(gaps) / sizeof(gaps[0]); ++i)
    if (c->gap && strcmp(c->gap, gaps[i]) == 0)
      return 1000 + i;
  return 0;
}

// These are compatibility identities, never a provider capability table.
int64_t zpf_column_public_property(int64_t id) {
  switch (id) {
  case ZPF_META_Name:
    return ZPFM_ITEM_PROP_NAME;
  case ZPF_META_Extension:
    return ZPFM_ITEM_PROP_EXT;
  case ZPF_META_Size:
    return ZPFM_ITEM_PROP_SIZE;
  case ZPF_META_PackSize:
    return ZPFM_ITEM_PROP_PACKED_SIZE;
  case ZPF_META_MTime:
    return ZPFM_ITEM_PROP_MTIME;
  case ZPF_META_CTime:
    return ZPFM_ITEM_PROP_CTIME;
  case ZPF_META_ATime:
    return ZPFM_ITEM_PROP_ATIME;
  case ZPF_META_Attrib:
    return ZPFM_ITEM_PROP_ATTRS;
  case ZPF_META_CRC:
    return ZPFM_ITEM_PROP_CRC;
  default:
    return ZPF_COLUMN_METADATA_SORT_BASE + id;
  }
}
int64_t zpf_column_metadata_state(int64_t id, int filesystem) {
  const int64_t legacy[] = {
      ZPF_META_Comment,    ZPF_META_NumSubDirs, ZPF_META_NumSubFiles, ZPF_META_Encrypted,
      ZPF_META_Method,     ZPF_META_Block,      ZPF_META_PosixAttrib, ZPF_META_User,
      ZPF_META_Group,      ZPF_META_UserId,     ZPF_META_GroupId,     ZPF_META_SymLink,
      ZPF_META_HardLink,   ZPF_META_Characts,   ZPF_META_DeviceMajor, ZPF_META_DeviceMinor,
      ZPF_META_ChangeTime, ZPF_META_INode,      ZPF_META_Links};
  if (filesystem && id == ZPF_META_SymLink)
    return 1019; // old POSIX Link chooser
  for (unsigned i = 0; i < sizeof(legacy) / sizeof(*legacy); ++i)
    if (legacy[i] == id)
      return 1000 + i;
  const auto prop = zpf_column_public_property(id);
  return prop < ZPF_COLUMN_METADATA_SORT_BASE ? prop : 2000 + id;
}
