#ifndef ZPFM_FILE_PARTS_H
#define ZPFM_FILE_PARTS_H
#include "../zpfm.h"
#include "../text/zpfm_text.h"
#ifdef __cplusplus
extern "C" {
#endif
/* Split File and Combine Files, checked and run as upstream's file manager
   does them (FileManager/SplitDialog.cpp, PanelSplitFile.cpp), ABI 1. sizes
   is the Split dialog's volume-size text; NULL combines a first part as
   upstream's CSplitVolName finds it (Archive/Common/MultiStream.h): digits
   after a dot, the last 0 or 1 after any zeros (name.001, name.000,
   name.00, name.0001, ...), or Linux split's names (xaa, name.aa), the parts
   that follow as it names them, Linux split's longer suffixes after xyz and
   89 included. The combined file is named by the name before the changing
   part, less one dot at its end ("file" when nothing is left).
   Their plan ("IDM_SPLIT", "IDM_COMBINE", commands/zpfm_command_plan.h)
   checks before any progress window and says upstream's message for the
   reason:
   - Split: "Incorrect volume size" keeps the dialog open; the other reasons
     come after it has closed and end the command. 100 volumes or more are
     confirmed ("Confirm Splitting", Yes default); then 2^29 volumes or more
     are refused ("too big number of parts"), which zpf_file_parts_check does
     not give.
   - Combine: NOT_SPLIT, ONE_PART and NO_DATA come before the dialog opens,
     OUTPUT_EXISTS after it has closed.
   - The output folder is made with zpf_transfer_target_make
     (transfer/zpfm_transfer_target.h): "Cannot create folder '{0}'" and the
     reason. */
#define ZPF_FILE_PARTS_ABI_VERSION INT64_C(1)
#define ZPF_PARTS_SIZE_INCORRECT INT64_C(1) /* "Incorrect volume size" */
#define ZPF_PARTS_NOT_FOUND INT64_C(2)      /* "Cannot find file" */
#define ZPF_PARTS_NOT_SMALLER INT64_C(3)    /* "Volume size must be smaller than size of original file" */
#define ZPF_PARTS_NOT_SPLIT INT64_C(4)      /* "Cannot detect file as split file" */
#define ZPF_PARTS_ONE_PART INT64_C(5)       /* "Cannot find more than one part of split file" */
#define ZPF_PARTS_NO_DATA INT64_C(6)        /* "No data" */
#define ZPF_PARTS_OUTPUT_EXISTS INT64_C(7)  /* "File {0} is already exist", with zpf_file_parts_output */
int64_t zpf_file_parts_abi_version(void);
/* Checks source and sizes, and sets *count (volumes or parts) and *total
   (bytes). With destination (the output folder), a Combine output already
   there is OUTPUT_EXISTS. Returns ZPFM_OK, a reason above, or a negative
   ZPFM_ERR_* (ZPFM_ERR_INVALID_ARG for missing arguments). */
int64_t zpf_file_parts_check(const char *source, const char *sizes, const char *destination, int64_t *count,
                             int64_t *total);
/* Writes the path a Combine of source writes in destination. Returns the bytes
   the path needs, including its NUL (copied only when capacity allows), or
   ZPF_PARTS_NOT_SPLIT or ZPFM_ERR_INVALID_ARG. */
int64_t zpf_file_parts_output(const char *source, const char *destination, char *out, int64_t capacity);
/* Runs the Split or Combine into destination, a folder made if needed, after
   the checks above, which it repeats (a reason gives ZPFM_ERR_INVALID_ARG).
   Split into 2^29 volumes or more is refused (ZPFM_ERR_INVALID_ARG). Output
   already there is never replaced. A failure that concerns a file is
   reported first as a ZPFM_UPDATE_ERROR event with the volume, part, output,
   source or folder path and the reason: ZPFM_ERR_ACCESS, ZPFM_ERR_NO_SPACE,
   ZPFM_ERR_TOO_LARGE, ZPFM_ERR_EXISTS, ZPFM_ERR_WRITE, ZPFM_ERR_NOT_FOUND or
   ZPFM_ERR_READ; the same reason is the result. Output larger than the
   destination's free space is refused before anything is written
   (ZPFM_ERR_NO_SPACE, naming the folder). A volume is made only when it
   has data, and an input that ends early ends the run, as upstream's reads
   end at the end of a file. After a failure or a cancel, completed volumes
   stay; the volume or combined file being written, which is incomplete, is
   removed, and one that cannot be is named as a failure is, with the reason
   it stays (the result is still the run's). Each volume Split makes, and
   each part Combine reads, is named as it starts with a ZPFM_UPDATE_ITEM
   event (ZPFM_STEP_PATH), as upstream's window names it; a nonzero return
   cancels. The progress callback's file counts are upstream's: Split's
   volumes in all and those made to their size, Combine's parts in all and
   those before the part being read. Callbacks are synchronous; the read callbacks' password is never
   used. */
int64_t zpf_file_parts_run(const char *source, const char *sizes, const char *destination,
                           const ZpfmUpdateCallbacks *callbacks, int64_t *count, int64_t *total);
/* The words of the dialogs and messages, upstream's, in the lookup's words.
   what is a reason above (OUTPUT_EXISTS names the file zpf_file_parts_output
   gives for source in destination), a negative ZPFM_ERR_* (its reason), or:
   - ZPF_PARTS_TEXT_INFO: the Combine dialog's information for source, as
     upstream's (PanelSplitFile.cpp): the combined file's name and an empty
     line, "Files: N    ( T bytes )", then the folder, the first two parts,
     "..." when more than three, and the last;
   - ZPF_PARTS_TEXT_CONFIRM: "Are you sure you want to split file into {0}
     volumes?" for value volumes;
   - ZPF_PARTS_TEXT_FOLDER: "Cannot create folder '{0}'" for destination,
     named with a '/' at its end as upstream names it, and, on the next line,
     the reason of the result value;
   - ZPF_PARTS_TEXT_SPLIT_TITLE, ZPF_PARTS_TEXT_COMBINE_TITLE: the dialog's
     title, "Split File" or "Combine Files", a space and source, the item as
     its panel names it, as upstream's (SplitDialog.cpp, PanelSplitFile.cpp).
   Buffer convention of zpfm_text.h. */
#define ZPF_PARTS_TEXT_INFO INT64_C(100)
#define ZPF_PARTS_TEXT_CONFIRM INT64_C(101)
#define ZPF_PARTS_TEXT_FOLDER INT64_C(102)
#define ZPF_PARTS_TEXT_SPLIT_TITLE INT64_C(103)
#define ZPF_PARTS_TEXT_COMBINE_TITLE INT64_C(104)
int64_t zpf_file_parts_text(int64_t what, const char *source, const char *destination, int64_t value,
                            ZpfTextLookup lookup, void *user, char *out, int64_t capacity);
/* Upstream's volume sizes to choose from (SplitUtils.cpp), for the Split
   dialog and Add to Archive's volumes: index from 0, ZPFM_ERR_NOT_FOUND past
   the last. Buffer convention of zpfm_text.h. */
int64_t zpf_volume_size_choice(int64_t index, char *out, int64_t capacity);
#ifdef __cplusplus
}
#endif
#endif
