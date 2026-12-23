/* zpfm.h — 7zpfm engine ABI (flat C).
 *
 * This is ALL a backend includes to reach the engine. Contract:
 *   - opaque handles only; no engine-internal type appears here;
 *   - all text crossing the seam is UTF-8 `const char *`; there is no wide type;
 *   - all scalars crossing the seam are exact-width int64_t / uint64_t — no 32-bit
 *     int crosses either, so every export and property scalar is int64-based;
 *   - properties are tagged POD (ZpfmProp); no vtables, no COM;
 *   - capability discovery is zpfm_abi_version() + zpfm_caps() only.
 *
 * Ownership rule that replaces a free function (no allocated memory crosses the
 * boundary, so there is no zpfm_free to forget):
 *   - property getters copy text into a buffer the caller supplies; the `str` of
 *     the returned ZpfmProp points into it and lives as long as the caller keeps
 *     it (ZPFM_TEXT_RESULT below). No call overwrites another call's result;
 *   - folder handles are owned by their context: zpfm_close(ctx) releases every
 *     folder opened on it and makes those handles invalid;
 *   - zpfm_strerror returns a static, process-lifetime string.
 *
 * ZPFM_ABI_VERSION is 2. See docs/abi.md for compatibility.
 * Settings/layout declarations live in their companion headers under port/abi/.
 */
#ifndef ZPFM_INC_H
#define ZPFM_INC_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Applied to every export by the engine build. Consumers may define ZPFM_API to
 * match their own linkage model (e.g. dllimport) before including this header. */
#ifndef ZPFM_API
#define ZPFM_API
#endif

/* ------------------------------------------------------------------ version */
#define ZPFM_ABI_VERSION 2

/* ----------------------------------------------------------------- results
 * Returned as int64_t by every call that reports them (typedef ZpfmResult).
 * The engine maps all internal codes through exactly one table in the core. */
typedef int64_t ZpfmResult;

#define ZPFM_OK                INT64_C(0)
#define ZPFM_ERR_INVALID_ARG   INT64_C(-1)
#define ZPFM_ERR_NO_MEM        INT64_C(-2)
#define ZPFM_ERR_NOT_FOUND     INT64_C(-3)
#define ZPFM_ERR_ABORTED       INT64_C(-4)
#define ZPFM_ERR_CRC           INT64_C(-5)
#define ZPFM_ERR_DATA          INT64_C(-6)
#define ZPFM_ERR_WRITE         INT64_C(-7)
#define ZPFM_ERR_NO_FORMAT     INT64_C(-8)
#define ZPFM_ERR_NOT_SUPPORTED INT64_C(-9)
#define ZPFM_ERR_EXISTS        INT64_C(-10)
/* Permission denied on an input or destination. */
#define ZPFM_ERR_ACCESS        INT64_C(-11)
/* An input could not be read (other than permission or absence). */
#define ZPFM_ERR_READ          INT64_C(-12)
/* Item results as upstream reports them: an encrypted item that failed its
 * check (or a handler that says so), a method this build cannot decode, and
 * data that ends early. */
#define ZPFM_ERR_WRONG_PASSWORD    INT64_C(-13)
#define ZPFM_ERR_UNSUPPORTED_METHOD INT64_C(-14)
#define ZPFM_ERR_UNEXPECTED_END    INT64_C(-15)
/* A destination that could not be written: no space left on it (ENOSPC,
 * EDQUOT), or a file too large for its filesystem (EFBIG). */
#define ZPFM_ERR_NO_SPACE          INT64_C(-16)
#define ZPFM_ERR_TOO_LARGE         INT64_C(-17)
/* An item changed while the operation used it; a move does not delete it,
 * and an archive that changed under its update is not replaced. */
#define ZPFM_ERR_CHANGED           INT64_C(-18)
/* A path longer than the system takes (ENAMETOOLONG), named with the path;
 * also an archive item's path longer than 128 KiB (ZPFM_TEXT_RESULT). */
#define ZPFM_ERR_NAME_TOO_LONG     INT64_C(-19)
/* System limits and failures, as the system names them: too many open files
 * (EMFILE, ENFILE), a thread that could not be started (upstream's "Can't
 * create thread"), and an input/output error (EIO) where the engine does not
 * say whether it read or wrote. */
#define ZPFM_ERR_TOO_MANY_FILES    INT64_C(-20)
#define ZPFM_ERR_THREAD            INT64_C(-21)
#define ZPFM_ERR_IO                INT64_C(-22)
/* Item results upstream names on their own (SetExtractErrorMessage): data the
 * archive does not hold, a damaged header, and data after the end of the
 * item's payload. */
#define ZPFM_ERR_UNAVAILABLE       INT64_C(-23)
#define ZPFM_ERR_HEADERS           INT64_C(-24)
#define ZPFM_ERR_DATA_AFTER_END    INT64_C(-25)
/* Links followed: a chain of links the system refuses to follow (ELOOP, in
 * the system's words), and a link in archive data that leads out of it (in
 * upstream's words for such a link). Each is left out; so is a link that
 * leads back into a folder it is reached through (ZPFM_ERR_LINK_BACK). */
#define ZPFM_ERR_LINK_LOOP         INT64_C(-26)
#define ZPFM_ERR_UNSAFE_LINK       INT64_C(-27)
/* Refusals that say why, where ZPFM_ERR_NOT_SUPPORTED would name a missing
 * capability: an operation in a folder an archive's listing names
 * [LONG_PATH], or on a path longer than 7zpfm keeps in its settings
 * (upstream's "The operation cannot be called from a folder that has a long
 * path."); a folder on an item's path that is now a symbolic link, which is
 * not followed ("The folder is a symbolic link"); and an item that is not a
 * regular file where the operation reads only those, such as a link Split,
 * Combine or Test does not follow ("Not a regular file or folder"). */
#define ZPFM_ERR_LONG_PATH         INT64_C(-28)
#define ZPFM_ERR_FOLDER_LINK       INT64_C(-29)
#define ZPFM_ERR_NOT_REGULAR       INT64_C(-30)
/* An operation that names one archive item where the folder holds two or
 * more of that name (a damaged or crafted archive): operations name items,
 * not rows, so it cannot tell them apart and is refused, in upstream's words
 * for such an archive ("Duplicate filename in archive"), the item named in an
 * event where the operation has events. */
#define ZPFM_ERR_DUPLICATE_NAME    INT64_C(-31)
/* A text holding a NUL, which C takes as its end: a frontend refuses it rather
 * than pass on the text before it (docs/abi.md). The engine never returns it;
 * its words are the frontends' one wording. */
#define ZPFM_ERR_TEXT_NUL          INT64_C(-32)
/* Links followed: a link that leads back into a folder it is reached through
 * (the folder the inputs are named from and those above it included), which
 * the system would follow again and again. It is left out, in 7zpfm's words
 * ("The link leads back into a folder that holds it"). */
#define ZPFM_ERR_LINK_BACK         INT64_C(-33)
#define ZPFM_ERR_INTERNAL      INT64_C(-99)
/* Positive results: the operation finished, but left out inputs it could not
 * list or open, each reported as it was left out. A move that left anything
 * out deleted none of its sources (SOURCES_RETAINED). Archive creation has the
 * same values (zpfm_archive.h). */
#define ZPFM_COMPLETED_WITH_OMISSIONS   INT64_C(1)
#define ZPFM_COMPLETED_SOURCES_RETAINED INT64_C(2)

/* Boolean values crossing the seam: exactly these, carried as int64_t. */
#define ZPFM_TRUE  INT64_C(1)
#define ZPFM_FALSE INT64_C(0)

/* -------------------------------------------------------------------- caps
 * Discovery bitmask returned by zpfm_caps(). A cleared bit is an honest absence:
 * the capability is not present in this engine build, it is not a hidden gap
 * (nor a probe without memory, which ends the process). */
#define ZPFM_CAP_ENGINE       (INT64_C(1) << 0)  /* engine responds to calls */
#define ZPFM_CAP_FORMAT_PROPS (INT64_C(1) << 1)  /* format table is queryable */
#define ZPFM_CAP_RAR          (INT64_C(1) << 2)  /* a Rar handler is registered */
#define ZPFM_CAP_FOLDER_OPEN  (INT64_C(1) << 3)  /* folder ops live */
#define ZPFM_CAP_RESORT       (INT64_C(1) << 4)  /* order vector */
#define ZPFM_CAP_FS_FOLDER    (INT64_C(1) << 5)  /* filesystem + virtual volumes navigation */
#define ZPFM_CAP_ALT_STREAMS  (INT64_C(1) << 6)  /* not offered */
#define ZPFM_CAP_CODEC_ICONS  (INT64_C(1) << 7)  /* icon map omitted */
#define ZPFM_CAP_SETTINGS     (INT64_C(1) << 8)  /* settings over seam */
#define ZPFM_CAP_SELECTION    (INT64_C(1) << 9)  /* three-way selection state */

#define ZPFM_CAP_COLUMNS (INT64_C(1) << 10) /* column-state persistence */
#define ZPFM_CAP_COMMANDS (INT64_C(1) << 11) /* registry + availability */
#define ZPFM_CAP_PLACES (INT64_C(1) << 12) /* favourites/history persistence */
#define ZPFM_CAP_PROPERTIES (INT64_C(1) << 13) /* read-only property snapshots */
#define ZPFM_CAP_BENCHMARK (INT64_C(1) << 14)
#define ZPFM_CAP_TRANSFER (INT64_C(1) << 15) /* copies and moves */
#define ZPFM_CAP_MUTATE (INT64_C(1) << 16)
#define ZPFM_CAP_VERIFY (INT64_C(1) << 17) /* Test and hashes */
#define ZPFM_CAP_LAUNCH (INT64_C(1) << 18)
/* bit 19 is not used */
#define ZPFM_CAP_SETTINGS_RESET (INT64_C(1) << 20) /* scope + atomic reset */
#define ZPFM_OPEN_DEFAULT INT64_C(0)
#define ZPFM_OPEN_INSIDE INT64_C(1)
#define ZPFM_OPEN_OUTSIDE INT64_C(2)
#define ZPFM_OPEN_VIEW INT64_C(3)
#define ZPFM_OPEN_EDIT INT64_C(4)
#define ZPFM_LAUNCH_INTERNAL INT64_C(1)
#define ZPFM_LAUNCH_EXTERNAL INT64_C(2)
/* File routing policy: positive LAUNCH flags or INVALID_ARG. Try INTERNAL first;
 * EXTERNAL fallback is permitted only after NO_FORMAT, never after a hard error.
 * Directory navigation and process creation remain native adapter operations. */
ZPFM_API int64_t zpfm_launch_policy(const char *name, int64_t mode);
/* Read FM/Viewer (0) or FM/Editor (1), UTF-8 command line, NUL-terminated.
 * Empty means native text-editor default. No shell expansion. Capacity includes NUL.
 * Invalid arguments/insufficient capacity return INVALID_ARG; a store that cannot be
 * read gives DATA (use the default), except NO_MEM and TOO_MANY_FILES. */
ZPFM_API int64_t zpfm_launch_command(int64_t editor, char *out, int64_t capacity);
/* Rename, Delete, Create Folder and Create File in a folder on disk
 * (zpf_mutate_path, mutate/zpfm_mutate_path.h). */
#define ZPFM_MUTATE_RENAME INT64_C(0)
#define ZPFM_MUTATE_DELETE INT64_C(1)
#define ZPFM_MUTATE_CREATE_FOLDER INT64_C(2)
#define ZPFM_MUTATE_CREATE_FILE INT64_C(3)
#define ZPFM_CAP_ALL (INT64_C(0x17FFFF))

/* Benchmark calls are single-caller; an internal worker publishes copied POD
 * snapshots. Stop is asynchronous. Close stops and joins (may block); never
 * unload the engine before close. Start while running is rejected. Strings in
 * snapshots/info are borrowed until the next same-handle poll / close.
 * complexity_log=34 and frequency=1 are GUI defaults; smaller workloads allow
 * bounded automated engine probes. Ratings are instructions/sec, speed bytes/sec.
 * Info: hardware_threads is the system's (the thread list goes to twice it),
 * the default threads the process's, as upstream's; the default dictionary
 * the largest whose run stays 1 MB within 15/16 of the RAM; cpu is the CPU's
 * name (GetCpuName_MultiLine), system the system and the CPU's features
 * (uname and on x86 the hypervisor, " : ", AddCpuFeatures). A snapshot's
 * total is set once every pass has finished, never after a stop; its log is
 * upstream's (zpf_benchmark_poll_text gives the frequency heading in a
 * lookup's words). A poll that cannot make the log for want of memory while
 * the run goes on returns ZPFM_ERR_NO_MEM and stops the run, which fails
 * with ZPFM_ERR_NO_MEM. */
typedef struct ZpfmBenchmark ZpfmBenchmark;
typedef struct ZpfmBenchOptions {
  int64_t dictionary;
  int64_t threads;
  int64_t passes;
  int64_t complexity_log;
  int64_t frequency;
} ZpfmBenchOptions;
typedef struct ZpfmBenchInfo {
  int64_t hardware_threads;
  int64_t ram_bytes;
  ZpfmBenchOptions defaults;
  const char *cpu;
  const char *system;
  const char *version;
} ZpfmBenchInfo;
typedef struct ZpfmBenchRow {
  int64_t samples;
  int64_t size;
  int64_t speed;
  int64_t usage;
  int64_t rating_per_usage;
  int64_t rating;
} ZpfmBenchRow;
#define ZPFM_BENCH_IDLE INT64_C(0)
#define ZPFM_BENCH_RUNNING INT64_C(1)
#define ZPFM_BENCH_FINISHED INT64_C(2)
#define ZPFM_BENCH_STOPPED INT64_C(3)
#define ZPFM_BENCH_FAILED INT64_C(4)
typedef struct ZpfmBenchSnapshot {
  int64_t state;
  int64_t result;
  int64_t elapsed_ms;
  int64_t passes;
  ZpfmBenchRow current[2];
  ZpfmBenchRow resulting[2];
  ZpfmBenchRow total;
  const char *log;
} ZpfmBenchSnapshot;
ZPFM_API int64_t zpfm_benchmark_open(ZpfmBenchmark **out);
ZPFM_API void zpfm_benchmark_close(ZpfmBenchmark *bench);
ZPFM_API int64_t zpfm_benchmark_info(ZpfmBenchmark *bench, ZpfmBenchInfo *out);
ZPFM_API int64_t zpfm_benchmark_memory(const ZpfmBenchOptions *options);
ZPFM_API int64_t zpfm_benchmark_start(ZpfmBenchmark *bench, const ZpfmBenchOptions *options);
ZPFM_API int64_t zpfm_benchmark_stop(ZpfmBenchmark *bench);
ZPFM_API int64_t zpfm_benchmark_poll(ZpfmBenchmark *bench, ZpfmBenchSnapshot *out);

/* Properties snapshot: owns UTF-8 rows independently of folder/context lifetime.
 * Open captures the core OPERATED selection. Count returns a nonnegative count
 * or INVALID_ARG for NULL. Get borrows strings until close; no scratch lifetime.
 * No mutation, deletion, recursion, or shell invocation occurs. Close accepts NULL.
 * APIs are UI-thread/single-caller, like folder/selection APIs. */
typedef struct ZpfmProperties ZpfmProperties;
typedef struct ZpfmPropertyRow { const char *name; const char *value; } ZpfmPropertyRow;

/* ----------------------------------------------------------- prop kinds */
#define ZPFM_KIND_NONE  INT64_C(0)
#define ZPFM_KIND_BOOL  INT64_C(1)  /* v.i64 is ZPFM_TRUE or ZPFM_FALSE */
#define ZPFM_KIND_I64   INT64_C(2)  /* v.i64 */
#define ZPFM_KIND_U64   INT64_C(3)  /* v.i64 holds the uint64 bit pattern */
#define ZPFM_KIND_STR   INT64_C(4)  /* v.str: UTF-8, NUL-terminated */
#define ZPFM_KIND_BYTES INT64_C(5)  /* v.bytes: opaque block, may contain NUL */

/* Tagged POD property. Exactly 32 bytes, alignment 8, in C11 and C++17 alike.
 * flags is reserved and must be 0. */
typedef struct ZpfmProp {
  int64_t kind;
  int64_t flags;
  union {
    int64_t i64;
    const char *str;
    struct {
      const void *ptr;
      int64_t len;
    } bytes;
  } v;
} ZpfmProp;

/* Layout is asserted, not admired — in both languages this header must compile in. */
#if defined(__STDC_VERSION__) && (__STDC_VERSION__ >= 201112L)
#define ZPFM_STATIC_ASSERT(cond, msg) _Static_assert(cond, msg)
#define ZPFM_ALIGNOF(t) _Alignof(t)
#elif defined(__cplusplus) && (__cplusplus >= 201103L)
#define ZPFM_STATIC_ASSERT(cond, msg) static_assert(cond, msg)
#define ZPFM_ALIGNOF(t) alignof(t)
#else
#define ZPFM_STATIC_ASSERT(cond, msg) extern int zpfm_static_assert_dummy[(cond) ? 1 : -1]
#define ZPFM_ALIGNOF(t) (sizeof(struct { t v; }) /* closest portable spelling */)
#endif

ZPFM_STATIC_ASSERT(sizeof(ZpfmProp) == 32, "ZpfmProp must be exactly 32 bytes");
ZPFM_STATIC_ASSERT(ZPFM_ALIGNOF(ZpfmProp) == 8, "ZpfmProp must have alignment 8");

/* --------------------------------------------------------------- prop ids */
/* Context properties, read by zpfm_ctx_get_prop(): */
#define ZPFM_INFO_ENGINE_VERSION INT64_C(1) /* STR, e.g. "26.06" */
#define ZPFM_INFO_FORMAT_COUNT   INT64_C(2) /* I64, == zpfm_format_count() */

/* Format properties, read by zpfm_format_get_prop(): */
#define ZPFM_FMT_PROP_NAME   INT64_C(0) /* STR  — format name, e.g. "7z" */
#define ZPFM_FMT_PROP_EXT    INT64_C(1) /* STR  — space-separated raw ext list */
#define ZPFM_FMT_PROP_UPDATE INT64_C(2) /* BOOL — format can be written */
#define ZPFM_FMT_PROP_FLAGS  INT64_C(3) /* U64  — raw engine flag word */

/* Folder properties, read by zpfm_folder_get_prop(): */
#define ZPFM_FOLDER_PROP_PATH    INT64_C(100) /* STR — canonical open path; reopening it
                                               *       reproduces exactly this folder */
#define ZPFM_FOLDER_PROP_PARENT  INT64_C(101) /* STR — parent path; ZPFM_KIND_NONE at virtual top */
#define ZPFM_FOLDER_PROP_NAME    INT64_C(102) /* STR — display name (last component) */
#define ZPFM_FOLDER_PROP_PROVIDER INT64_C(103) /* I64 — one of ZPFM_PROVIDER_* below */
#define ZPFM_FOLDER_PROP_SORT_ID INT64_C(104) /* I64 — sort id currently applied */
#define ZPFM_FOLDER_PROP_SORT_ASCENDING INT64_C(105) /* BOOL — direction currently applied */
#define ZPFM_FOLDER_PROP_SORT_RAW INT64_C(106) /* BOOL — raw mode currently applied */
#define ZPFM_FOLDER_PROP_READ_ONLY INT64_C(107) /* BOOL - read-only state of the open chain */
/* READ_ONLY is the port of the panel's read-only input (vendor PanelMenu.cpp
 * IsThereReadOnlyFolder): TRUE iff a folder in the open chain answers the vendor
 * kpidReadOnly folder property with boolean true. A provider that does not answer
 * it - the filesystem provider, exactly where vendor CFSFolder does not - is
 * honestly FALSE, never a guess. Command enable-sets gate on it (consumer A and
 * the full command registry); no new caps bit: it rides ZPFM_CAP_FOLDER_OPEN. */

#define ZPFM_PROVIDER_FS               INT64_C(0)
#define ZPFM_PROVIDER_ARCHIVE_ROOT     INT64_C(1)
#define ZPFM_PROVIDER_ARCHIVE_INSIDE   INT64_C(2)
#define ZPFM_PROVIDER_VOLUMES          INT64_C(3)
#define ZPFM_PATH_VOLUMES "zpfm:volumes"
/* Filesystem navigation (ZPFM_CAP_FS_FOLDER) includes the virtual Volumes folder.
 * Open ZPFM_PATH_VOLUMES with folder_open; PATH echoes this identity, NAME is
 * "Volumes", PARENT is NONE, READ_ONLY is TRUE (the list cannot be modified).
 * Filesystem "/" has PARENT ZPFM_PATH_VOLUMES. Ordinary directory parents are
 * unchanged. Volume item NAME is its mount path; item PATH is the absolute
 * filesystem identity to open, never joined to the virtual folder identity.
 * IS_FOLDER is TRUE; unsupported volume metadata is NONE. Linux lists root plus
 * mounted block/network/user FUSE storage, excluding system pseudo-filesystems.
 * Discovery is a snapshot at open; reopening refreshes mounted volumes. */

/* Item properties, read by zpfm_folder_get_item_prop(). An absent vendor
 * value crosses as ZPFM_KIND_NONE (honest absence), never as a zero guess.
 * Times are raw Windows FILETIME wire (100 ns ticks since 1601-01-01) in U64;
 * ATTRS are Windows attribute bits (POSIX dirs/files high-detected by the core). */
#define ZPFM_ITEM_PROP_NAME        INT64_C(1)  /* STR */
#define ZPFM_ITEM_PROP_PATH        INT64_C(2)  /* STR — Volumes: absolute mount path; FS: NAME; archive: item path
                                               * inside the archive, '/'-joined, archive '\'
                                               * separator converted, trailing '/' stripped */
#define ZPFM_ITEM_PROP_SIZE        INT64_C(3)  /* U64 */
#define ZPFM_ITEM_PROP_PACKED_SIZE INT64_C(4)  /* U64 */
#define ZPFM_ITEM_PROP_ATTRS       INT64_C(5)  /* U64 */
#define ZPFM_ITEM_PROP_IS_FOLDER   INT64_C(6)  /* BOOL */
#define ZPFM_ITEM_PROP_MTIME       INT64_C(7)  /* U64 FILETIME */
#define ZPFM_ITEM_PROP_CTIME       INT64_C(8)  /* U64 FILETIME */
#define ZPFM_ITEM_PROP_ATIME       INT64_C(9)  /* U64 FILETIME */
#define ZPFM_ITEM_PROP_CRC         INT64_C(10) /* U64 */
#define ZPFM_ITEM_PROP_EXT         INT64_C(11) /* STR */
#define ZPFM_ITEM_PROP_IS_DELETED  INT64_C(12) /* BOOL; NONE when provider does not answer */

/* ------------------------------------------------------------ sort
 * Sort crosses the seam as a materialised order vector + resort(), never as a
 * comparator callback. The engine owns the comparator; the
 * backend reads the order vector and the sort-state triple (folder props 104-106). */

/* Sort ids: the item props above (NAME..EXT) plus two raw-only ids. SHA1/CHECKSUM
 * are sortable but not readable as item props yet — sorting on them is real
 * (handler-stored raw values, compared byte-wise); value projection is a later step.
 * Win32-only raw props (NtSecurity, NtReparse) are not exposed on this host: honest
 * absence, no sort id exists for them. */
#define ZPFM_SORT_ID_NAME        ZPFM_ITEM_PROP_NAME        /* INT64_C(1) */
#define ZPFM_SORT_ID_PATH        ZPFM_ITEM_PROP_PATH        /* INT64_C(2) */
#define ZPFM_SORT_ID_SIZE        ZPFM_ITEM_PROP_SIZE        /* INT64_C(3) */
#define ZPFM_SORT_ID_PACKED_SIZE ZPFM_ITEM_PROP_PACKED_SIZE /* INT64_C(4) */
#define ZPFM_SORT_ID_ATTRS       ZPFM_ITEM_PROP_ATTRS       /* INT64_C(5) */
#define ZPFM_SORT_ID_IS_FOLDER   ZPFM_ITEM_PROP_IS_FOLDER   /* INT64_C(6) */
#define ZPFM_SORT_ID_MTIME       ZPFM_ITEM_PROP_MTIME       /* INT64_C(7) */
#define ZPFM_SORT_ID_CTIME       ZPFM_ITEM_PROP_CTIME       /* INT64_C(8) */
#define ZPFM_SORT_ID_ATIME       ZPFM_ITEM_PROP_ATIME       /* INT64_C(9) */
#define ZPFM_SORT_ID_CRC         ZPFM_ITEM_PROP_CRC         /* INT64_C(10) */
#define ZPFM_SORT_ID_EXT         ZPFM_ITEM_PROP_EXT         /* INT64_C(11) */
#define ZPFM_SORT_ID_SHA1        INT64_C(12) /* raw-only sort id */
#define ZPFM_SORT_ID_CHECKSUM    INT64_C(13) /* raw-only sort id */

/* resort() `ascending` argument. ZPFM_SORT_DEFAULT applies the upstream
 * column-click rule (vendor UI/FileManager/PanelSort.cpp SortItemsWithPropID):
 * same sort id as current -> toggle the current direction; new sort id -> its
 * default direction, DESC for {SIZE, PACKED_SIZE, CTIME, ATIME, MTIME} and ASC
 * for everything else (including the raw ids). */
#define ZPFM_SORT_ASC     INT64_C(1)
#define ZPFM_SORT_DESC    INT64_C(0)
#define ZPFM_SORT_DEFAULT INT64_C(-1)

/* resort() `raw` argument. ZPFM_SORT_RAW_AUTO applies the vendor SetSortRawStatus
 * rule for this host's sortable set: raw is on iff the sort id is SHA1 or CHECKSUM. */
#define ZPFM_SORT_DISPLAY   INT64_C(0)
#define ZPFM_SORT_RAW       INT64_C(1)
#define ZPFM_SORT_RAW_AUTO  INT64_C(-1)

/* Comparator semantics kept from vendor PanelSort.cpp CompareItems/CompareItems2:
 * folders always sort before files regardless of direction (the dir check returns
 * before the direction negation); the sort prop is followed by up to two tiebreak
 * passes (NAME natural order, then PREFIX — the items' folders in Flat View, equal
 * otherwise);
 * equal pairs keep provider load order, so the order vector is a total order.
 * A raw-mode pass compares handler raw data byte-wise; where the provider exposes
 * no raw value for the prop the pass yields "equal" and the tiebreak chain decides
 * (empty raw sorts before present raw). No silent stub: every rule above is
 * exercised by the project's tests against golden vectors. */

/* ------------------------------------------------------------- handles */
/* Opaque. Never inspected, only passed back. ZpfmFolder operations are below;
 * zpfm_caps() reports ZPFM_CAP_FOLDER_OPEN only while they work. */
typedef struct ZpfmCtx ZpfmCtx;
typedef struct ZpfmFolder ZpfmFolder;

/* ---------------------------------------------------------------- exports
 * The shared library exports only the symbols in abi_exports.txt. */

/* Returns ZPFM_ABI_VERSION (2). Always succeeds. */
ZPFM_API int64_t zpfm_abi_version(void);

/* Capability bitmask: ZPFM_CAP_* ORed, derived from the live engine at call
 * time — a cleared bit is a real absence, not a compile-time assertion. A
 * probe that runs out of memory ends the process at the fatal exit (a fixed
 * line on stderr, then _Exit; core/os/fatal_exit.hpp), and one that throws
 * anything else (a programming error) ends it saying why: never a cleared
 * bit. Any thread may call; the folder probe runs once, at the first call. */
ZPFM_API int64_t zpfm_caps(void);

/* Static UTF-8 message for a result code; never NULL, never empty, one row per
 * ZpfmResult code (unknown codes get a fixed fallback row). */
ZPFM_API const char *zpfm_strerror(int64_t result);

/* Sets the terminate seam (core/os/fatal_exit.hpp) for a frontend whose entry
 * is not C++: from then on a std::bad_alloc that reaches std::terminate (one
 * leaving a destructor or another noexcept function) ends the process at the
 * fatal exit, a fixed line on stderr and status 1, not the runtime's message
 * and SIGABRT; every other ending goes to the handler it replaced. Call it
 * first at the start, before anything else allocates; a second call does
 * nothing. Allocates nothing and always succeeds. */
ZPFM_API void zpfm_out_of_memory_exit_at_terminate(void);

/* Open a context. No options are defined: opts NULL or "" succeeds and stores a
 * context in *out_ctx. Any other opts fails ZPFM_ERR_INVALID_ARG; the first
 * unknown key is echoed verbatim (UTF-8) into the context message, retrievable
 * with zpfm_last_message(*out_ctx, ...) — *out_ctx is still set on this failure
 * so the caller can read the message and must zpfm_close() it. */
ZPFM_API int64_t zpfm_open(const char *opts, ZpfmCtx **out_ctx);

/* Close a context. NULL is allowed and does nothing. */
ZPFM_API void zpfm_close(ZpfmCtx *ctx);

/* Copy the context's last message (UTF-8) into buf, NUL-terminated. Returns the
 * bytes required including the NUL, or 0 when there is no message (buf is then
 * left as it is). A message is never cut: when cap does not exceed its length,
 * buf receives an empty text (buf[0] is NUL) and the result is still the bytes
 * required, so retry with a buffer that large. buf NULL or cap <= 0 queries
 * the size without copying. Unlike ZPFM_TEXT_RESULT's getters, a short buffer
 * is written. */
ZPFM_API int64_t zpfm_last_message(ZpfmCtx *ctx, char *buf, int64_t cap);

ZPFM_API int64_t zpfm_properties_open(ZpfmFolder *folder, ZpfmProperties **out);
ZPFM_API void zpfm_properties_close(ZpfmProperties *snapshot);
ZPFM_API int64_t zpfm_properties_count(const ZpfmProperties *snapshot);
ZPFM_API int64_t zpfm_properties_get(const ZpfmProperties *snapshot, int64_t index, ZpfmPropertyRow *out);

/* ZPFM_TEXT_RESULT: the property getters below take a caller text buffer. A STR
 * value is copied into text with its NUL, prop->v.str points at text, and the
 * result is ZPFM_OK. When capacity does not exceed the value's length nothing is
 * copied, v.str is NULL and the result is the capacity required (length + 1,
 * always positive): retry with a buffer at least that large. text may be NULL
 * when capacity is 0. Other kinds ignore the buffer. Negative results are errors.
 * Text from an archive is cut at 128 KiB, on a whole character, and " ..."
 * follows; an archive item's NAME or PATH that long is ZPFM_ERR_NAME_TOO_LONG. */

/* Read a context property into *prop (kind ZPFM_KIND_NONE on NOT_FOUND).
 * ZPFM_TEXT_RESULT. */
ZPFM_API int64_t zpfm_ctx_get_prop(ZpfmCtx *ctx, int64_t prop_id, ZpfmProp *prop,
    char *text, int64_t capacity);

/* Number of registered archive formats. Returns ZPFM_OK and *out_count. */
ZPFM_API int64_t zpfm_format_count(int64_t *out_count);

/* Read a format property into *prop (kind ZPFM_KIND_NONE when the format
 * carries no value for it). A prop_id that is not a ZPFM_FMT_PROP_* returns
 * ZPFM_ERR_NOT_SUPPORTED, whatever format_index is; otherwise format_index
 * outside [0, count) returns ZPFM_ERR_NOT_FOUND. ZPFM_TEXT_RESULT; safe to
 * call from any thread. */
ZPFM_API int64_t zpfm_format_get_prop(int64_t format_index, int64_t prop_id, ZpfmProp *prop,
    char *text, int64_t capacity);

/* ---- folder ops. Requires ZPFM_CAP_FOLDER_OPEN | ZPFM_CAP_FS_FOLDER. ---- */

/* Open ZPFM_PATH_VOLUMES or a folder by POSIX path: filesystem dir, archive file (as root folder), or a
 * dir inside an archive ("<archive-path>/<dir>..."), classified in that order —
 * an existing directory wins even when named like an archive, and so does a
 * symbolic link to one. The path must be
 * absolute (except ZPFM_PATH_VOLUMES), must not contain "." or ".." components or an empty one (a
 * repeated '/', as in "/a//b" or "/a//"), and one trailing '/' is stripped (except for the root
 * "/"). Errors: ZPFM_ERR_INVALID_ARG (bad form or
 * NULL args); ZPFM_ERR_NOT_FOUND (nothing exists at the path, or a descent
 * component is not a dir inside the opened archive); ZPFM_ERR_NO_FORMAT (the
 * longest existing file prefix will not open as an archive). On error *out_folder
 * is NULL; the context message may carry detail (zpfm_last_message). On success the folder
 * is already sorted by its fresh-state triple (see zpfm_folder_get_order), so a client
 * may paint without calling zpfm_folder_resort. */
ZPFM_API int64_t zpfm_folder_open(ZpfmCtx *ctx, const char *path, ZpfmFolder **out_folder);

/* Synchronous read callbacks, never retained: they run within the call they are
 * given to, one at a time, but not all on the caller's thread, since upstream's
 * coder and decoder threads call some (docs/abi.md).
 * Do not re-enter or close this context from a callback. NULL callbacks are allowed.
 * progress receives cumulative files/bytes; -1 means unknown. Nonzero return
 * cancels the open (ZPFM_ERR_ABORTED). It is also called before starting work.
 * password returns OK and a borrowed UTF-8 string (empty is valid), copied before
 * the next callback; any nonzero return cancels. NULL string / invalid UTF-8 is
 * INVALID_ARG. No automatic password retry.
 * Missing password callback returns NOT_SUPPORTED if a password is requested.
 * A wrong password yields NO_FORMAT (or DATA/CRC), as upstream's open reports it
 * after asking (S_FALSE: "Cannot open encrypted archive. Wrong password?"). A
 * failure to read or allocate keeps its own reason (READ, ACCESS, NO_MEM).
 * Pause by blocking a callback in the client, not by touching the context from
 * another thread. Callbacks and user must remain alive until this call returns.
 * No handle is published on failure. struct_size must equal sizeof this struct.
 */
typedef struct ZpfmReadCallbacks {
  int64_t struct_size;
  void *user;
  int64_t (*progress)(void *user, int64_t total_files, int64_t total_bytes,
                      int64_t completed_files, int64_t completed_bytes);
  int64_t (*password)(void *user, const char **utf8_password);
} ZpfmReadCallbacks;
/* Copies and moves (zpf_transfer_ask in transfer/zpfm_transfer_ask.h; into
 * or out of an archive's view, zpf_operation_mutation_transfer): a synchronous,
 * isolated operation context. Items are UTF-8 relative child names, resolved
 * freshly (never stale view/provider indices). Destination is an existing
 * folder. Collisions return ERR_EXISTS unless REPLACE is explicitly
 * authorized, or, with an ask callback, are decided one at a time between
 * filesystem folders as upstream's file manager does. Reload listings after
 * any result.
 * Move deletes source only after destination success; errors can leave copies.
 * A named pipe, device or socket is left out and reported (INPUT_SKIPPED with
 * ZPFM_ERR_NOT_REGULAR), and the copy goes on; a move that left one out keeps
 * its sources. Callbacks run on the calling thread.
 * Unreadable filesystem inputs are handled as upstream's file manager does. A
 * chosen filesystem item that has gone is left out and reported (INPUT_SKIPPED
 * with ZPFM_ERR_NOT_FOUND), as upstream's "Cannot find the file". A
 * filesystem copy creates a directory it cannot list empty and goes on, but
 * stops at a file it cannot open (an UPDATE_ERROR event names it). A copy into
 * an archive leaves out both. A copy or move from one archive into another
 * leaves out an item whose name the stage's filesystem treats as an earlier
 * item's (case or normalisation twins), with ERR_EXISTS; out of an archive
 * such an item meets an existing file, asked about or refused as above.
 * Either way the result is then COMPLETED_WITH_OMISSIONS, or
 * COMPLETED_SOURCES_RETAINED for a move, which then deletes no source. A
 * destination that cannot be written stops the operation and is named, as
 * upstream names it: an UPDATE_ERROR event with its path and reason
 * (ERR_ACCESS, ERR_NO_SPACE, ERR_TOO_LARGE, ERR_EXISTS or ERR_WRITE), or
 * upstream's UPDATE_MESSAGE "Cannot create folder : <path>".
 * A move within one filesystem renames each item: it reads nothing, and only
 * what it left out (reported as above) stays.
 * A move's source that changed after it was copied is named with ERR_CHANGED
 * and nothing is deleted; one that cannot be removed is named the same way
 * ("Cannot remove folder : <path>" for a folder). Only update events report
 * the paths.
 * A copy between filesystem folders preserves symbolic link objects and exact
 * target bytes, without following or rewriting them; a copy into an archive
 * follows them, as Add does. */
#define ZPFM_TRANSFER_MOVE INT64_C(1)
#define ZPFM_TRANSFER_REPLACE INT64_C(2)
/* Single filesystem item, destination is a new absolute name in source folder.
 * Used by Shift+F5; may combine with REPLACE, never MOVE. */
#define ZPFM_TRANSFER_COPY_TO_SAME INT64_C(4)
/* Single filesystem item; destination is its new absolute path, whose folder
 * exists (upstream's copy or move of one item to the path typed for it). May
 * combine with MOVE and REPLACE; never inside the item itself. */
#define ZPFM_TRANSFER_TO_NAME INT64_C(8)
/* Out of an archive into a folder on disk: each item under its own name, with
 * what is inside it, without its folders below the panel's folder (a Flat
 * View or Tree view item's), as another program receives items dragged to
 * it. Refused for items on disk and into an archive. */
#define ZPFM_TRANSFER_OWN_NAMES INT64_C(16)
/* Test and hashes (zpf_verify_text and its variants, checksum/zpfm_checksum.h): method
 * "Test" or an upstream hash method (CRC32, CRC64, SHA256, *, etc.). Fresh name
 * resolution; recursive FS hashes, selected archives tested in FS,
 * selected members tested or hashed in archives. Result text is borrowed only
 * during report(), on the calling thread. Reports include per-file digests and
 * upstream data/name sums; failure is never success. No writes. Read callbacks
 * provide cancellation/pause/password as above; Test of archives in a folder
 * asks once for the run (archive/zpfm_password_retry.h).
 * As upstream does, a hash follows links and leaves out what it cannot find,
 * list, open or read: a selected item that has gone, a dangling link, a FIFO
 * or device, a link back into a folder being walked, a directory's contents, a
 * file. Each is reported, "Errors: N" follows, and the result is
 * COMPLETED_WITH_OMISSIONS. In an archive each member is hashed as a stream,
 * a link as its stored data; a damaged member is left out the same way. Test
 * goes on past an item that fails and an archive that cannot be opened or
 * tested, as upstream does; the result is then the first failure, without
 * "Everything is Ok". Each one is also reported with an update event. */
typedef void (*ZpfmReportFn)(void *user, const char *text);
/* Update callbacks: copies and moves, archive updates, extraction and Test
 * take them; read provides progress/password/pause.
 * Both struct sizes must match exactly. NULL callbacks/event are allowed.
 * Events are synchronous and borrowed only during the call. The callbacks run
 * one at a time within the operation's call, but not all on the calling thread:
 * upstream's coder and decoder threads call the progress, the events and the
 * installed size observer too (docs/abi.md). Never re-enter the
 * operation, mutate its inputs, or throw across C. Keep user/data alive until
 * return. path is UTF-8 path/diagnostic text (empty if unavailable), result is
 * a ZpfmResult. COMPRESS includes processing existing archive data; event counts
 * are provider-dependent, not one-per-item.
 * Nonzero event return cancels for SCAN, COMPRESS, DELETE, COMMIT_BEGIN,
 * ITEM, ARCHIVE, INPUT_SKIPPED and DATA_AFTER_END; ERROR, ITEM_ERROR,
 * ENCRYPTED_ERROR, COMMITTED and the ITEM that clears the window once an
 * archive is in place or done with are notifications whose returns are
 * ignored. What a MESSAGE's nonzero return does depends on where it is
 * emitted: it cancels a move or an Add at a mount point left out, and
 * Extract of archives on disk at an archive that does not open (upstream's
 * Extract checks its stop before the next archive or after the last), and is
 * ignored for a failure an extraction or a Test lists as it goes on, as
 * ITEM_ERROR's is (archive/zpfm_password_retry.h holds those failures until
 * a remembered password asked about is settled); a MESSAGE that names the failure an
 * operation stops at, a refusal before any work included, ends it with that
 * failure whatever the return. An archive update fails closed after an
 * ERROR; extraction and Test
 * report each failing item with ITEM_ERROR, ENCRYPTED_ERROR (or MESSAGE) and
 * go on, as upstream does (docs/abi.md). An operation that stops at a failure
 * closes with it: an ERROR naming nothing (empty path) whose result is the
 * operation's, after any that named the failure; a progress window says it
 * once more as its last row, as upstream's ends with a message box giving it
 * (zpf_operation_event_text). None closes after a cancel, after an operation
 * that went on past the failures it listed (its result is the first of
 * them), or for a copy or move between folders on disk, which upstream ends
 * as a cancel. COMMITTED means one archive was
 * replaced, not that a whole move succeeded; every archive replaced is said
 * so, whatever the result. Refresh after every result.
 * Progress counters can restart between phases; -1 means unknown. Passwords
 * are requested for existing encryption only, cached separately per endpoint;
 * this API does not enable encryption on an unencrypted destination.
 * No post-commit cancellation of that archive; a later move deletion can fail
 * or cancel, leaving both copies. Return value is authoritative.
 */
#define ZPFM_UPDATE_SCAN INT64_C(1)
#define ZPFM_UPDATE_COMPRESS INT64_C(2)
#define ZPFM_UPDATE_DELETE INT64_C(3)
#define ZPFM_UPDATE_COMMIT_BEGIN INT64_C(4)
#define ZPFM_UPDATE_COMMITTED INT64_C(5)
#define ZPFM_UPDATE_ERROR INT64_C(6)
/* An input was left out because it could not be listed or opened; the
 * operation goes on. path is the input, result its reason: ZPFM_ERR_ACCESS,
 * ZPFM_ERR_NOT_FOUND or ZPFM_ERR_READ. Reported once per input; nonzero return
 * cancels. The same kind as ZPF_ARCHIVE_INPUT_SKIPPED in zpfm_archive.h. */
#define ZPFM_UPDATE_INPUT_SKIPPED INT64_C(1013)
/* A message from extraction, a copy or an archive update, to be shown as it
 * is, as upstream's file manager lists it: path is the whole message (it names
 * the item and gives the reason) and result the failure it counts as.
 * Extraction and copies go on. A mode or time that cannot be set is reported
 * this way, and so is a temporary archive that cannot be made or put in place,
 * which stops the update. */
#define ZPFM_UPDATE_MESSAGE INT64_C(1014)
/* Data after the end of a block, found while an archive is repacked: a warning,
 * and the update goes on. path is the member upstream names with it, result
 * ZPFM_OK. Upstream's file manager lists it in the user's language as "There
 * are some data after the end of the payload data : " and the member
 * (IDS_EXTRACT_MSG_DATA_AFTER_END). Nonzero return cancels. */
#define ZPFM_UPDATE_DATA_AFTER_END INT64_C(1015)
/* An item of an encrypted archive that failed, as ZPFM_UPDATE_ERROR: path is
 * the item and result its own reason (ZPFM_ERR_CRC, ZPFM_ERR_DATA,
 * ZPFM_ERR_UNEXPECTED_END and the others), or ZPFM_ERR_WRONG_PASSWORD when the
 * handler says the password is wrong. Upstream's file manager lists it on one
 * row as "<reason> : Wrong password? : <item>", or "Wrong password : <item>"
 * for the handler's own claim (SetExtractErrorMessage), after the archive's
 * path as ZPFM_UPDATE_ITEM_ERROR; zpf_operation_event_text does too. A
 * notification: extraction and Test go on, and the return is ignored. */
#define ZPFM_UPDATE_ENCRYPTED_ERROR INT64_C(1016)
/* The item an operation is at, as upstream's progress window shows it
 * (IDT_PROGRESS_STATUS and IDT_PROGRESS_FILE_NAME): path is the item (its
 * path in the archive, or on disk), a folder's ending in '/', and result its
 * step, a ZPFM_STEP_* below; zpf_operation_event_changes (progress/zpfm_progress.h) says
 * what it changes in the window. Nonzero return cancels, except for the
 * ITEM that clears the window once an archive is in place or done with.
 * Emitted by extraction, Test, hashes, copies, Split and Combine and archive
 * updates, once per item. */
#define ZPFM_UPDATE_ITEM INT64_C(1017)
/* The item only; the status stays (upstream's Set_FilePath). */
#define ZPFM_STEP_PATH INT64_C(0)
/* The status is cleared (a step upstream has no word for). */
#define ZPFM_STEP_BLANK INT64_C(1)
/* Upstream's words for the item's step: extraction's ask modes, then an
 * update's operations (NUpdateNotifyOp, kAdd to kHeader). */
#define ZPFM_STEP_EXTRACTING INT64_C(2)
#define ZPFM_STEP_TESTING INT64_C(3)
#define ZPFM_STEP_SKIPPING INT64_C(4)
#define ZPFM_STEP_READING INT64_C(5)
#define ZPFM_STEP_ADDING INT64_C(6)
#define ZPFM_STEP_UPDATING INT64_C(7)
#define ZPFM_STEP_ANALYZING INT64_C(8)
#define ZPFM_STEP_REPLICATING INT64_C(9)
#define ZPFM_STEP_REPACKING INT64_C(10)
#define ZPFM_STEP_DELETING INT64_C(11)
#define ZPFM_STEP_HEADER INT64_C(12)
/* A hash of files on disk (PanelCrc.cpp): the status is path, the folder it
 * hashes in; the item stays. */
#define ZPFM_STEP_FOLDER INT64_C(13)
/* The archive an operation starts on, named at the end of its progress
 * window's title (upstream's Set_TitleFileName): path is the archive's path.
 * Extract and Test of archives on disk, Add. Nonzero return cancels. */
#define ZPFM_UPDATE_ARCHIVE INT64_C(1018)
/* An item that failed while it was extracted, tested or hashed, or while an
 * archive was repacked, as ZPFM_UPDATE_ERROR: path is the item and result its
 * reason (ZPFM_ERR_CRC, ZPFM_ERR_DATA, ZPFM_ERR_UNEXPECTED_END and the
 * others). Upstream's file manager lists it on one row as "<reason> :
 * <item>", in the words of its item list (SetExtractErrorMessage);
 * zpf_operation_event_text does too. Extract and Test of archives on disk
 * list the archive's path once before its first failing item, as a
 * ZPFM_UPDATE_MESSAGE with result ZPFM_OK. A notification: the operation goes
 * on, and the return is ignored. */
#define ZPFM_UPDATE_ITEM_ERROR INT64_C(1019)
typedef struct ZpfmUpdateCallbacks {
  int64_t struct_size;
  ZpfmReadCallbacks read;
  int64_t (*event)(void *user, int64_t kind, const char *path, int64_t result);
} ZpfmUpdateCallbacks;
ZPFM_API int64_t zpfm_folder_open_with_callbacks(ZpfmCtx *ctx, const char *path,
    const ZpfmReadCallbacks *callbacks, ZpfmFolder **out_folder);

/* Close a folder early. Must be a folder of this ctx not yet closed (folders are
 * ctx-owned; zpfm_close() releases any still open). A second close returns
 * ZPFM_ERR_INVALID_ARG. */
ZPFM_API int64_t zpfm_folder_close(ZpfmCtx *ctx, ZpfmFolder *folder);

/* Number of items in the folder. Item indices make no ordering promise beyond
 * provider order (the sort ops below add the order vector + resort); the FS provider's
 * provider-order is raw codepoint-name order. */
ZPFM_API int64_t zpfm_folder_get_num_items(ZpfmFolder *folder, int64_t *out_num);

/* Read a folder-level prop (see ZPFM_FOLDER_PROP_*). Unknown prop_id →
 * ZPFM_ERR_NOT_FOUND. PARENT may come back ZPFM_KIND_NONE (filesystem root).
 * ZPFM_TEXT_RESULT. */
ZPFM_API int64_t zpfm_folder_get_prop(ZpfmFolder *folder, int64_t prop_id, ZpfmProp *prop,
    char *text, int64_t capacity);

/* Read one item prop (see ZPFM_ITEM_PROP_*). item_index outside [0, num_items) or
 * unknown prop_id → ZPFM_ERR_INVALID_ARG. Absent vendor values return OK with
 * prop->kind == ZPFM_KIND_NONE. ZPFM_TEXT_RESULT. */
ZPFM_API int64_t zpfm_folder_get_item_prop(ZpfmFolder *folder, int64_t item_index,
    int64_t prop_id, ZpfmProp *prop, char *text, int64_t capacity);

/* ---- sort ops. Requires ZPFM_CAP_RESORT. No ordering promise changes: */
/* item indices in zpfm_folder_get_item_prop stay PROVIDER-order indices; the */
/* sort result is read as a permutation via zpfm_folder_get_order. */

/* Apply a sort: recompute this folder's order vector and its sort-state triple.
 * sort_id: a ZPFM_SORT_ID_* value; ascending / raw: the argument values documented
 * in the sort section. NULL args or any other value → ZPFM_ERR_INVALID_ARG. On
 * success the state triple (folder props 104/105/106) and the order vector are
 * updated together; on failure both keep their previous values. */
ZPFM_API int64_t zpfm_folder_resort(ZpfmFolder *folder, int64_t sort_id,
    int64_t ascending, int64_t raw);

/* Read position `pos` of the order vector: *out_item_index is the provider-order
 * item index to display at that position. pos outside [0, num_items) or NULL args
 * → ZPFM_ERR_INVALID_ARG. The vector is materialised at open by the folder's
 * fresh-state triple (NAME, ascending, folders grouped first, matching the reference
 * FM), so it is never the provider/identity order; it changes only via resort. */
ZPFM_API int64_t zpfm_folder_get_order(ZpfmFolder *folder, int64_t pos,
    int64_t *out_item_index);

/* Column state uses stable presentation column ids (Name=1), independent of paths.
 * Order is array order, including hidden columns; Name must be first and visible.
 * Widths are logical pixels, 1..32768. At most 256 unique positive ids.
 * load: NULL/0 queries count; absent returns OK with count=0; insufficient capacity
 * returns INVALID_ARG with required count and leaves the buffer untouched.
 * save validates the entire array and atomically replaces the folder type's state.
 * Storage failures return WRITE/DATA, never success; no general SETTINGS capability.
 */
typedef struct ZpfmColumnState {
  int64_t id;
  int64_t visible;
  int64_t width;
} ZpfmColumnState;
ZPFM_API int64_t zpfm_folder_columns_load(ZpfmFolder *folder, ZpfmColumnState *columns,
                                       int64_t capacity, int64_t *count);
ZPFM_API int64_t zpfm_folder_columns_save(ZpfmFolder *folder, const ZpfmColumnState *columns,
                                       int64_t count);

/* ---- selection ops. Requires ZPFM_CAP_SELECTION. ----
 * Three independent states per open folder, owned by the core, never by a
 * backend widget (the 7zFM tri-state: keyboard focus vs control-side selection
 * vs marked selection; vendor PanelSelect.cpp / PanelListNotify.cpp):
 *   focus  — one item index or -1: the keyboard cursor row.
 *   os     — set of item indices: the control-side selection highlight.
 *   marked — set of item indices: the operation target; the status-bar count
 *            uses operated below; the tint subject reads marked.
 * Sets are keyed by PROVIDER item index, so they survive a resort unchanged;
 * display rows come from the order vector. A shift range is a DISPLAY-position
 * range mapped through that vector. Fresh state: focus -1, anchor -1, both sets
 * empty. `os` mirrors `marked` after every op — the upstream detail-view
 * equivalence (native selection and _selectedStatusVector sync bidirectionally);
 * the two sets stay separate because the operated rule reads them separately:
 * operated = marked when non-empty, else the focus item iff it is OS-selected
 * (vendor Get_ItemIndices_Operated). Normal-mode seam operations synchronize
 * both sets; independent-state fallback is tested inside the core without a
 * public state-injection operation. Alternative-selection mode is not exposed. */
#define ZPFM_SEL_OS       INT64_C(0)
#define ZPFM_SEL_MARKED   INT64_C(1)
#define ZPFM_SEL_OPERATED INT64_C(2)
/* Query kind only: the operated items, or every item of the folder (in item
 * order) when none is operated, as upstream's Get_ItemIndices_OperSmart for
 * Test, Copy To, Move To, CRC and Extract in an archive's view. */
#define ZPFM_SEL_OPERATED_SMART INT64_C(3)

/* zpfm_folder_sel_apply ops. arg = item index unless stated. Invalid arg,
 * unknown op, out-of-range item or NULL args -> ZPFM_ERR_INVALID_ARG; a
 * refused apply changes no state. */
#define ZPFM_SEL_OP_CLICK       INT64_C(0) /* replace: focus=os=marked={item}; anchor=item */
#define ZPFM_SEL_OP_CTRL_CLICK  INT64_C(1) /* toggle item in marked; os=marked; focus=anchor=item */
#define ZPFM_SEL_OP_SHIFT_CLICK INT64_C(2) /* marked = exactly the display range anchor..item, rest cleared; anchor kept */
#define ZPFM_SEL_OP_MOVE        INT64_C(3) /* arrows: focus=os=marked={item}; anchor=item */
#define ZPFM_SEL_OP_SHIFT_MOVE  INT64_C(4) /* normal shift+arrows: replace by anchor..item display range; anchor kept */
#define ZPFM_SEL_OP_TOGGLE      INT64_C(5) /* Ins: toggle marked at focus, then focus advances one display row and becomes marked (vendor OnInsert) */
#define ZPFM_SEL_OP_SELECT_ALL  INT64_C(6) /* arg ZPFM_TRUE select / ZPFM_FALSE clear (KillSelection = clear); focus/anchor kept */
#define ZPFM_SEL_OP_INVERT      INT64_C(7) /* marked = ~marked; os = marked; focus/anchor kept */

ZPFM_API int64_t zpfm_folder_sel_apply(ZpfmFolder *folder, int64_t op, int64_t arg);
/* SELECTION: upstream wildcard (* and ?) over item names, including directories.
 * select is BOOL; matches change membership only, preserving focus/anchor and
 * nonmatches. UTF-8 mask; errors leave membership unchanged (except live-count
 * clamping). No regex or shell expansion. */
ZPFM_API int64_t zpfm_folder_sel_mask(ZpfmFolder *folder, const char *mask, int64_t select);

/* Read the focus item index (*out_item -1 when none). NULL args -> INVALID_ARG. */
ZPFM_API int64_t zpfm_folder_sel_focus(ZpfmFolder *folder, int64_t *out_item);

/* Count of the named set (OPERATED per the rule above). NULL -> INVALID_ARG. */
ZPFM_API int64_t zpfm_folder_sel_count(ZpfmFolder *folder, int64_t what,
    int64_t *out_count);

/* Membership query: ZPFM_TRUE / ZPFM_FALSE. item outside [0, num_items) or
 * NULL args -> ZPFM_ERR_INVALID_ARG. */
ZPFM_API int64_t zpfm_folder_sel_contains(ZpfmFolder *folder, int64_t what,
    int64_t item);

/* Enumerate the named set, ascending provider item index: position `pos` of
 * that ordering -> *out_item_index. pos outside [0, count) -> INVALID_ARG. */
ZPFM_API int64_t zpfm_folder_sel_at(ZpfmFolder *folder, int64_t what,
    int64_t pos, int64_t *out_item);

/* Favourites/history: application-shared persistent state, requires CAP_PLACES.
 * get(kind, -1) returns I64 count; otherwise STR (ZPFM_TEXT_RESULT). Bookmarks
 * always have ten slots (unset = empty STR); history has 0..100 newest-first.
 * Successful displayed navigation calls history_visit with its canonical folder.
 * Replace commits a dialog's retained history only on OK; input is an array of
 * STR properties (flags=0), max 100. Case-insensitive duplicates keep the first.
 * Paths must be valid UTF-8, <=4096 bytes, but history_visit keeps nothing for
 * a longer folder and returns OK, and bookmark_set refuses one with
 * LONG_PATH. Empty stored strings are preserved.
 * bookmark_set writes at once; history_visit and replace change the history
 * the process keeps, written at Exit (places/zpfm_places.h,
 * zpf_places_history_save), as upstream's.
 * Failed writes return WRITE and retain previous state. No general SETTINGS bit.
 */
#define ZPFM_BOOKMARK_COUNT INT64_C(10)
#define ZPFM_HISTORY_LIMIT INT64_C(100)
#define ZPFM_PLACES_BOOKMARKS INT64_C(0)
#define ZPFM_PLACES_HISTORY INT64_C(1)
ZPFM_API int64_t zpfm_places_get(ZpfmCtx *ctx, int64_t kind, int64_t index, ZpfmProp *out,
    char *text, int64_t capacity);
ZPFM_API int64_t zpfm_bookmark_set(ZpfmCtx *ctx, int64_t slot, ZpfmFolder *folder);
ZPFM_API int64_t zpfm_history_visit(ZpfmFolder *folder);
ZPFM_API int64_t zpfm_history_replace(ZpfmCtx *ctx, const ZpfmProp *paths, int64_t count);

/* ---- command registry, requires ZPFM_CAP_COMMANDS.
 * Immutable process-lifetime strings; enumeration order is stable resource ID order.
 * id=-1 means an undefined/commented resource symbol, never dispatchable.
 * kind: 0 action, 1 container/range base, 2 retired/undefined.
 * Registry indices, not resource IDs, identify entries in these calls.
 */
typedef struct ZpfmCommand {
  int64_t id;
  const char *symbol;
  const char *label; /* resource mnemonic/hint text; symbol fallback for dynamic entries */
  int64_t kind;
} ZpfmCommand;
#define ZPFM_CMD_WIRED          (INT64_C(1) << 0)
#define ZPFM_CMD_HASH_FOLDER    (INT64_C(1) << 1)
#define ZPFM_CMD_ALT_SUPPORTED  (INT64_C(1) << 2)
#define ZPFM_CMD_DIFF_CONFIGURED (INT64_C(1) << 3)
/* Bits 4 and 5 are unused and refused: 7zFM's version-control commands are
   absent (DIVERGENCES.md). */
#define ZPFM_CMD_CLIPBOARD_FILES (INT64_C(1) << 6) /* the clipboard holds files (Paste) */
/* Context facts supplied by the presentation controller. WIRED must be set only
 * for a real installed handler, never merely because a menu item exists.
 * Folder provider/read-only/operated selection, a checksum view and what an
 * archive view can change are read by the core, not supplied by a toolkit
 * selection model; nothing is opened. NULL folder permits only window-level
 * actions. Flags never grant engine capabilities. Query again on
 * context/selection changes.
 * reason: 0 enabled; 1 non-action; 2 unwired or capability missing; 3 no folder;
 * 4 read-only; 5 hash provider; 6 requires one filesystem file; 7 requires one item;
 * 8 alternate streams unavailable; 9 diff unconfigured; 10 unused (7zFM's
 * version-control commands are absent, non-actions);
 * 11 transfer unavailable (nothing to transfer, Volumes, or missing capability).
 * 12 mutation unavailable here (a command this folder has no such operation for).
 * 13 hash unavailable (nothing to hash, Volumes, or VERIFY missing).
 * 14 the archive changed since it was opened; 15 the archive cannot be changed
 * (zpf_command_gate gives the ZPF_OPERATION_MUTATION_* reason); 16 nothing
 * selected; 17 a folder among items that must be files; 18 a move out of an
 * archive inside an archive; 19 unavailable in this kind of folder; 20 the
 * clipboard holds no files.
 * Copy To, Move To, Test and the hashes, and Extract in an archive's view, act
 * on every item when none is selected (ZPFM_SEL_OPERATED_SMART).
 * UI must disable on any nonzero reason; this API executes nothing.
 */
ZPFM_API int64_t zpfm_command_count(void);
ZPFM_API int64_t zpfm_command_get(int64_t index, ZpfmCommand *out);
ZPFM_API int64_t zpfm_command_state(int64_t index, ZpfmFolder *folder,
                                  int64_t flags, int64_t *reason);

#ifdef __cplusplus
} /* extern "C" */
#endif

#endif /* ZPFM_INC_H */
