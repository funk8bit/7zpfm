#ifndef ZPFM_TRASH_H
#define ZPFM_TRASH_H
#include "../zpfm.h"
#include "../text/zpfm_text.h"
#ifdef __cplusplus
extern "C" {
#endif
/* Moving a selection to the Trash, sequenced as the desktop's file operation
   that upstream hands it to (FileManager/PanelOperations.cpp, SHFileOperation):
   one item at a time. An item that cannot be moved is asked about: Try Again
   moves it again, Skip leaves it where it is and goes on (for every later item
   that cannot be moved too, when asked for all), Cancel stops, leaving later
   items untried. A move that runs out of memory is never asked about: it ends
   the run, which the frontend reports as out of memory, later items untried.
   Nothing is ever deleted permanently instead. The run is plain data the
   frontend owns, one per selection. */
#define ZPF_TRASH_ABI_VERSION INT64_C(1)
/* Answers about an item that could not be moved. */
#define ZPF_TRASH_TRY_AGAIN INT64_C(1)
#define ZPF_TRASH_SKIP INT64_C(2)
#define ZPF_TRASH_CANCEL INT64_C(3)
/* What the frontend does next: move run->item (or finish once the run is
   done), or ask about run->item. */
#define ZPF_TRASH_NEXT INT64_C(0)
#define ZPF_TRASH_ASK INT64_C(1)
typedef struct ZpfTrashRun {
  int64_t struct_size;
  int64_t count;     /* items selected */
  int64_t item;      /* the item to move; count once every item was tried */
  int64_t moved;     /* items moved to the Trash */
  int64_t skipped;   /* items left where they were */
  int64_t skip_all;  /* nonzero: later items that cannot be moved are skipped */
  int64_t cancelled; /* nonzero: stopped; later items were not tried */
  int64_t result;    /* ZPFM_OK, or what ended the run without a question
                        (ZPFM_ERR_NO_MEM); later items were not tried */
} ZpfTrashRun;
int64_t zpf_trash_abi_version(void);
/* Starts a run over count items. run->struct_size must be set. */
int64_t zpf_trash_begin(ZpfTrashRun *run, int64_t count);
/* The result of moving run->item, as the move gave it: ZPFM_OK when it went
   to the Trash, a negative result when it did not. Returns NEXT (moved, or
   skipped without asking after a Skip for all: the frontend lists it with its
   reason) or ASK; for ZPFM_ERR_NO_MEM, ZPFM_ERR_NO_MEM: the run ends
   (run->result) with nothing asked or listed, and the frontend ends with that
   result, reported. A positive result is refused (ZPFM_ERR_INVALID_ARG). */
int64_t zpf_trash_result(ZpfTrashRun *run, int64_t result);
/* The answer about run->item; all nonzero makes a Skip hold for later items.
   Returns NEXT: Try Again leaves run->item to be moved again, Skip moves on
   (the frontend lists the item with its reason), Cancel ends the run. */
int64_t zpf_trash_answer(ZpfTrashRun *run, int64_t answer, int64_t all);
/* Nonzero once every item was tried or the run was cancelled or ended. */
int64_t zpf_trash_done(const ZpfTrashRun *run);
/* Whether Delete moves items on disk to the Trash: never with Shift
   (permanent nonzero), else as Options' "Use Trash" says (Options/UseTrash,
   a 7zpfm option standing in for the system's Recycle Bin setting 7zFM
   relies on, DIVERGENCES.md); a value that cannot be read leaves it on, as
   upstream's registry reads leave a default. 1 or 0. */
int64_t zpf_delete_uses_trash(int64_t permanent);
/* Delete's confirmation, as upstream's DeleteItems words it: part 0 its title
   ("Confirm File Delete", "Confirm Folder Delete", "Confirm Multiple File
   Delete"), part 1 its question for one file or one folder (name, as the
   panel shows it; folder nonzero) or count items; worded for the Trash when
   trash is nonzero (DIVERGENCES.md: 7zFM leaves that question to the
   system). Which answer is the default is the plan's
   (ZPF_DELETE_PLAN_YES). Buffer convention as zpfm_text.h. */
int64_t zpf_delete_question_text(int64_t trash, int64_t count, const char *name, int64_t folder, int64_t part,
    ZpfTextLookup lookup, void *user, char *out, int64_t capacity);
/* A permanent delete in a folder on disk, as upstream's CFSFolder::Delete:
   each name in turn (relative to root, as zpf_mutate_path takes it: never
   through a link), progress after each (completed_files of total_files, the
   names' count), Cancel between items (ZPFM_ERR_ABORTED). The first item that
   cannot be deleted stops it: it is listed (ZPFM_UPDATE_MESSAGE: the item and
   its reason, zpf_mutate_failure_text's) and its result returned; the items
   after it are left. */
int64_t zpf_delete_items(const char *root, const char *const *names, int64_t count,
    const ZpfmUpdateCallbacks *callbacks);
#ifdef __cplusplus
}
#endif
#endif
