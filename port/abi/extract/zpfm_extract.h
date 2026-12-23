#ifndef ZPFM_EXTRACT_H
#define ZPFM_EXTRACT_H
#include <stdint.h>
#include "../zpfm_settings.h"
#ifdef __cplusplus
extern "C" {
#endif
/* Internal static presentation ABI. Borrowed UTF-8 lasts until mutation/close.
   Return 0 on success and -1 (ZPFM_ERR_INVALID_ARG) for an invalid call;
   zpf_extract_open and zpf_extract_set_text, which copy their texts, return
   ZPFM_ERR_NO_MEM (-2) when memory runs out. A failed call leaves
   state/output unchanged. */
enum { ZPF_EXTRACT_ABI_VERSION=1 };
enum { ZPF_E_PATH_MODE, ZPF_E_OVERWRITE_MODE, ZPF_E_SPLIT, ZPF_E_ELIM_DUP,
       ZPF_E_SHOW_PASSWORD, ZPF_E_SECURITY, ZPF_E_OPTION_COUNT };
enum { ZPF_E_DIRECTORY, ZPF_E_NAME, ZPF_E_PASSWORD, ZPF_E_TEXT_COUNT };
enum { ZPF_E_CAP_SECURITY=1, ZPF_E_CAP_EXECUTE=2, ZPF_E_CAP_HELP=4 };
typedef struct zpf_extract zpf_extract;
typedef struct { int64_t abi_version, caps; } zpf_extract_info;
int zpf_extract_open(int64_t version, const char *directory, const char *name, zpf_extract **out);
void zpf_extract_close(zpf_extract *model);
int zpf_extract_info_get(const zpf_extract *model, zpf_extract_info *out);
/* The choices of ZPF_E_PATH_MODE or ZPF_E_OVERWRITE_MODE, by index from 0, as
   the dialog's drop-downs list them; NULL past the last. The path modes are
   zpfm_extract_run.h's path_mode: "Full pathnames", "No pathnames" and
   "Absolute pathnames". Static English, for the lookup's words. */
const char *zpf_extract_choice(int option, int64_t index);
int zpf_extract_get(const zpf_extract *model, int option, int64_t *out);
int zpf_extract_set(zpf_extract *model, int option, int64_t value);
const char *zpf_extract_text(const zpf_extract *model, int field);
int zpf_extract_set_text(zpf_extract *model, int field, const char *value);
/* The dialog's remembered choices, as upstream's NExtract::CInfo keeps them
   (ZipRegistry.cpp): Extraction/ExtractMode in upstream's path modes (0 full;
   1, current paths, read as full, as upstream's dialog reads it; 2 no paths;
   absolute paths, 3, are not remembered: read as absent and saved as 0),
   Extraction/OverwriteMode (0..4), Extraction/SplitDest (the separate folder,
   on by default), Extraction/ElimDup and Extraction/ShowPassword (off by
   default; the password question shares it, zpf_password_show_load). Load
   sets the model's options from each value that can be read; one that is
   absent or cannot be read keeps the model's default, as upstream reads each
   registry value; load returns ZPFM_OK, or ZPFM_ERR_NO_MEM when a value could
   not be read for want of memory. Save writes the five and returns ZPFM_OK or
   the store's reason; upstream ignores a failed save (CInfo::Save), and so do
   the frontends, except ZPFM_ERR_NO_MEM, which ends 7zpfm at the fatal exit
   (core/os/fatal_exit.hpp). get and set are the store's (zpfm_settings_get
   and zpfm_settings_set, or a frontend's link to them): the model itself needs no
   engine. */
typedef int64_t (*ZpfExtractSettingsGet)(const char *key, int64_t type, ZpfmSetting *out, char *text,
                                         int64_t capacity);
typedef int64_t (*ZpfExtractSettingsSet)(const char *key, int64_t type, const ZpfmSetting *value);
int64_t zpf_extract_load(zpf_extract *model, ZpfExtractSettingsGet get);
int64_t zpf_extract_save(const zpf_extract *model, ZpfExtractSettingsSet set);
/* The folder box's text as the dialog opens, from the folder it proposes and
   the separate folder's name, as upstream's OnInit splits its proposed path
   (the folder, then the archive's subfolder): with the separate folder on
   (split nonzero) the folder alone, the name shown apart; with it off the
   whole path, the folder and the name, the name hidden. A '*' (several
   archives) is kept, for each archive's name to replace (zpf_extract_batch).
   No trailing '/', except the root. Returns the bytes needed with the NUL
   (ZPFM_TEXT_RESULT), ZPFM_ERR_INVALID_ARG or ZPFM_ERR_NO_MEM. */
int64_t zpf_extract_open_text(const char *folder, const char *name, int64_t split, char *out,
                              int64_t capacity);
/* The folder the Extract dialog proposes, and that a relative folder typed
   there is taken against (zpf_extract_destination). For archives in a folder
   on disk (view 0) it is panel, that folder, as upstream's
   CPanel::ExtractArchives proposes it. For items of an archive's view (view 1,
   panel the view's folder) it is the folder upstream's Copy dialog proposes
   there (App.cpp, OnCopy): other, the other panel's folder, when it is a
   folder on disk, else the folder that holds the archive
   (Reduce_Path_To_RealFileSystemPath). other is NULL for the 7-Zip submenu,
   which extracts beside the archive (DIVERGENCES.md). No trailing
   '/', except the root. Returns the bytes needed with the NUL
   (ZPFM_TEXT_RESULT), ZPFM_ERR_INVALID_ARG when panel is not absolute, or
   ZPFM_ERR_NO_MEM. */
int64_t zpf_extract_proposal(const char *panel, int64_t view, const char *other, char *out, int64_t capacity);
/* The folder the Extract dialog's fields name, as upstream's OK reads them
   (ExtractDialog.cpp): directory and name trimmed of spaces, tabs and line
   breaks, and name, unless NULL, appended. A relative directory is taken
   against base, the dialog's proposal (DIVERGENCES.md: upstream takes it
   against its working folder); an empty one is base. "." and ".." are
   resolved by name, as upstream's GetFullPath. A '*' stays, for each
   archive's name to replace (zpf_extract_batch). No trailing '/', except the
   root. Returns the bytes needed with the NUL (ZPFM_TEXT_RESULT),
   ZPFM_ERR_INVALID_ARG when base is not absolute, or ZPFM_ERR_NO_MEM. */
int64_t zpf_extract_destination(const char *base, const char *directory, const char *name, char *out,
                                int64_t capacity);
/* 1 when the 7-Zip submenu's Extract to "name/" removes a duplicated root
   folder: the 7-Zip options' "Eliminate duplication of root folder"
   (Options/ElimDupExtract), on unless set off, as upstream's
   CContextMenuInfo; else 0; ZPFM_ERR_NO_MEM when it could not be read for
   want of memory. */
int64_t zpf_extract_to_eliminates(void);
#ifdef __cplusplus
}
#endif
#endif
