/* Internal static metadata extension. No additions to the frozen dynamic ABI.
 */
#ifndef ZPFM_METADATA_H
#define ZPFM_METADATA_H
#include "../zpfm.h"
#ifdef __cplusplus
extern "C" {
#endif
#define ZPF_METADATA_ABI_VERSION INT64_C(2)
/* Stable version 2 IDs, independent of the public item/sort IDs. Checked against the
   pinned provider schema at compile time. Raw properties add RAW_BASE. */
#define ZPF_META_RAW_BASE INT64_C(4294967296)
#define ZPF_META_NoProperty INT64_C(0)
#define ZPF_META_MainSubfile INT64_C(1)
#define ZPF_META_HandlerItemIndex INT64_C(2)
#define ZPF_META_Path INT64_C(3)
#define ZPF_META_Name INT64_C(4)
#define ZPF_META_Extension INT64_C(5)
#define ZPF_META_IsDir INT64_C(6)
#define ZPF_META_Size INT64_C(7)
#define ZPF_META_PackSize INT64_C(8)
#define ZPF_META_Attrib INT64_C(9)
#define ZPF_META_CTime INT64_C(10)
#define ZPF_META_ATime INT64_C(11)
#define ZPF_META_MTime INT64_C(12)
#define ZPF_META_Solid INT64_C(13)
#define ZPF_META_Commented INT64_C(14)
#define ZPF_META_Encrypted INT64_C(15)
#define ZPF_META_SplitBefore INT64_C(16)
#define ZPF_META_SplitAfter INT64_C(17)
#define ZPF_META_DictionarySize INT64_C(18)
#define ZPF_META_CRC INT64_C(19)
#define ZPF_META_Type INT64_C(20)
#define ZPF_META_IsAnti INT64_C(21)
#define ZPF_META_Method INT64_C(22)
#define ZPF_META_HostOS INT64_C(23)
#define ZPF_META_FileSystem INT64_C(24)
#define ZPF_META_User INT64_C(25)
#define ZPF_META_Group INT64_C(26)
#define ZPF_META_Block INT64_C(27)
#define ZPF_META_Comment INT64_C(28)
#define ZPF_META_Position INT64_C(29)
#define ZPF_META_Prefix INT64_C(30)
#define ZPF_META_NumSubDirs INT64_C(31)
#define ZPF_META_NumSubFiles INT64_C(32)
#define ZPF_META_UnpackVer INT64_C(33)
#define ZPF_META_Volume INT64_C(34)
#define ZPF_META_IsVolume INT64_C(35)
#define ZPF_META_Offset INT64_C(36)
#define ZPF_META_Links INT64_C(37)
#define ZPF_META_NumBlocks INT64_C(38)
#define ZPF_META_NumVolumes INT64_C(39)
#define ZPF_META_TimeType INT64_C(40)
#define ZPF_META_Bit64 INT64_C(41)
#define ZPF_META_BigEndian INT64_C(42)
#define ZPF_META_Cpu INT64_C(43)
#define ZPF_META_PhySize INT64_C(44)
#define ZPF_META_HeadersSize INT64_C(45)
#define ZPF_META_Checksum INT64_C(46)
#define ZPF_META_Characts INT64_C(47)
#define ZPF_META_Va INT64_C(48)
#define ZPF_META_Id INT64_C(49)
#define ZPF_META_ShortName INT64_C(50)
#define ZPF_META_CreatorApp INT64_C(51)
#define ZPF_META_SectorSize INT64_C(52)
#define ZPF_META_PosixAttrib INT64_C(53)
#define ZPF_META_SymLink INT64_C(54)
#define ZPF_META_Error INT64_C(55)
#define ZPF_META_TotalSize INT64_C(56)
#define ZPF_META_FreeSpace INT64_C(57)
#define ZPF_META_ClusterSize INT64_C(58)
#define ZPF_META_VolumeName INT64_C(59)
#define ZPF_META_LocalName INT64_C(60)
#define ZPF_META_Provider INT64_C(61)
#define ZPF_META_NtSecure INT64_C(62)
#define ZPF_META_IsAltStream INT64_C(63)
#define ZPF_META_IsAux INT64_C(64)
#define ZPF_META_IsDeleted INT64_C(65)
#define ZPF_META_IsTree INT64_C(66)
#define ZPF_META_Sha1 INT64_C(67)
#define ZPF_META_Sha256 INT64_C(68)
#define ZPF_META_ErrorType INT64_C(69)
#define ZPF_META_NumErrors INT64_C(70)
#define ZPF_META_ErrorFlags INT64_C(71)
#define ZPF_META_WarningFlags INT64_C(72)
#define ZPF_META_Warning INT64_C(73)
#define ZPF_META_NumStreams INT64_C(74)
#define ZPF_META_NumAltStreams INT64_C(75)
#define ZPF_META_AltStreamsSize INT64_C(76)
#define ZPF_META_VirtualSize INT64_C(77)
#define ZPF_META_UnpackSize INT64_C(78)
#define ZPF_META_TotalPhySize INT64_C(79)
#define ZPF_META_VolumeIndex INT64_C(80)
#define ZPF_META_SubType INT64_C(81)
#define ZPF_META_ShortComment INT64_C(82)
#define ZPF_META_CodePage INT64_C(83)
#define ZPF_META_IsNotArcType INT64_C(84)
#define ZPF_META_PhySizeCantBeDetected INT64_C(85)
#define ZPF_META_ZerosTailIsAllowed INT64_C(86)
#define ZPF_META_TailSize INT64_C(87)
#define ZPF_META_EmbeddedStubSize INT64_C(88)
#define ZPF_META_NtReparse INT64_C(89)
#define ZPF_META_HardLink INT64_C(90)
#define ZPF_META_INode INT64_C(91)
#define ZPF_META_StreamId INT64_C(92)
#define ZPF_META_ReadOnly INT64_C(93)
#define ZPF_META_OutName INT64_C(94)
#define ZPF_META_CopyLink INT64_C(95)
#define ZPF_META_ArcFileName INT64_C(96)
#define ZPF_META_IsHash INT64_C(97)
#define ZPF_META_ChangeTime INT64_C(98)
#define ZPF_META_UserId INT64_C(99)
#define ZPF_META_GroupId INT64_C(100)
#define ZPF_META_DeviceMajor INT64_C(101)
#define ZPF_META_DeviceMinor INT64_C(102)
#define ZPF_META_DevMajor INT64_C(103)
#define ZPF_META_DevMinor INT64_C(104)
#define ZPF_META_UNKNOWN INT64_C(-1)
#define ZPF_META_TIME INT64_C(6)
#define ZPF_META_SORTABLE INT64_C(1)
#define ZPF_META_LAZY INT64_C(2)
/* The provider names the column (an id past ZPF_META_DevMinor, a raw property
   included): its name is shown as it is. Any other name is a standard
   caption, shown translated. */
#define ZPF_META_NAMED INT64_C(4)
typedef struct ZpfMetadata ZpfMetadata;
typedef struct ZpfMetadataColumn {
  int64_t id, kind, flags;
  const char *name; /* untranslated standard caption or literal custom name */
} ZpfMetadataColumn;
typedef struct ZpfMetadataValue {
  int64_t kind;
  int64_t
      number; /* signed value / exact unsigned bit pattern / FILETIME ticks */
  int64_t precision, nanosecond_tail; /* TIME: source precision and ns % 100 */
  const char *text;                   /* literal UTF-8 for STR */
  const char *display; /* shared upstream property formatting; no translation */
  const void *bytes;
  int64_t byte_count;
} ZpfMetadataValue;
int64_t zpf_metadata_abi_version(void);
/* Retains the exact live provider and existing source guard, never reopens it.
   Handle survives folder/context close. Serialize calls with that provider.
   Column names last until close; values are copied into the caller's buffer.
   No write authority. Opening a handle on a source another program replaced,
   changed or removed returns ERR_CHANGED, as zpf_metadata_resort does; a
   handle already open goes on answering from the provider it retained, the
   listing as it was read. */
int64_t zpf_metadata_open(const ZpfmFolder *, ZpfMetadata **);
void zpf_metadata_close(ZpfMetadata *);
int64_t zpf_metadata_count(const ZpfMetadata *);
int64_t zpf_metadata_column(const ZpfMetadata *, int64_t index,
                            ZpfMetadataColumn *);
/* Unsupported column => NOT_SUPPORTED; supported absent value => OK + NONE;
   provider errors propagate. Values are literal, not escaped operation names.
   STR text, display text and BYTES are copied into buffer in that order, text
   and display each with a NUL; display is always present. The pointers in the
   value point into buffer. A positive result is the capacity the value needs
   (ZPFM_TEXT_RESULT, zpfm.h); buffer is then untouched and the value zeroed. */
int64_t zpf_metadata_get(ZpfMetadata *, int64_t item, int64_t id,
                         ZpfMetadataValue *, char *buffer, int64_t capacity);
/* Publishes through zpfm_folder_get_order; leaves selection indexed by
   provider. Ascending uses existing ASC/DESC/DEFAULT constants. Raw inferred
   from ID. Public sort IDs stay frozen; metadata sort state uses 2^40 +
   metadata ID. With CAP_UNSORTED, NoProperty requests provider-load order
   within folders-first groups (both directions); it is not a metadata column.
   DEFAULT, as upstream's SortItemsWithPropID: the property sorted by, named by
   a public or a metadata id, reverses; another starts ascending, except Size,
   Packed Size and the times, which start descending. A panel sorts through its
   view (zpf_view_sort), which also remembers the sort. No raw-property
   comparison. */
int64_t zpf_metadata_resort(ZpfmFolder *, int64_t id, int64_t ascending);
/* Explicit, cancellable FS directory totals. Never called by get/open/sort.
   scan follows no directory symlinks; publishes totals only after success.
   As upstream's, a folder inside that cannot be listed counts with nothing
   in it; running out of descriptors or memory fails the scan, and a folder
   that changes meanwhile is ZPFM_ERR_CHANGED.
   Refresh/reopen discards cached totals. callbacks may be NULL. */
int64_t zpf_metadata_scan(ZpfmFolder *, int64_t item,
                          const ZpfmReadCallbacks *);
/* View (F3) as 7zFM's (PanelItems.cpp EditItem): in a folder on disk, each
   folder among the operated items (ZPFM_SEL_OPERATED: the selected items, or
   else the focused one) has its totals counted, as zpf_metadata_scan counts
   them, in item order; *counted says how many. With none (or not on disk)
   nothing is counted and View opens the focused file. A folder that cannot
   be counted is passed over, the others counted; the result is the first
   one's reason, and *failed its item (-1 for none). A cancel, or running out
   of memory or descriptors, stops it with that result; the folders counted
   before keep their totals. (7zFM counts a folder it cannot read as empty
   and says nothing.) */
int64_t zpf_metadata_scan_operated(ZpfmFolder *, const ZpfmReadCallbacks *,
                                   int64_t *counted, int64_t *failed);
#ifdef __cplusplus
}
#endif
#endif
