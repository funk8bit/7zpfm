#ifndef ZPFM_TRANSFER_ASK_H
#define ZPFM_TRANSFER_ASK_H
#include "../archive/zpfm_operation_identity.h"
#include "../zpfm.h"
#ifdef __cplusplus
extern "C" {
#endif
/* A filesystem copy or move into a folder that already holds some of the
   names, decided one item at a time as upstream's file manager decides it
   (CopyFile_Ask, AskWrite), instead of the up-front ZPFM_ERR_EXISTS:
   - a folder that meets a folder merges without a question;
   - a file that meets a file asks ask: replace it, skip it, give the incoming
     file a free name (upstream's Auto Rename, name_N), or stop;
   - a file that meets a folder is listed with ZPFM_UPDATE_MESSAGE ("Cannot
     replace folder with file with same name : <path>"), skipped, and counts
     as a failure; the rest is copied;
   - a folder that meets a file stops the operation, listed the same way
     ("Cannot create folder : <path>", ZPFM_ERR_EXISTS).
   A move that skipped a file deletes none of its sources: it lists the file
   with ZPFM_UPDATE_INPUT_SKIPPED (ZPFM_ERR_EXISTS) and returns
   ZPFM_COMPLETED_SOURCES_RETAINED. A copy leaves a skipped file out quietly,
   as upstream does, and so does a move within one filesystem, which renames.
   flat selects zpf_flat_transfer's lexical selections. Source and destination
   are folders on disk: an archive, or a folder in one, at either end is
   ZPFM_ERR_INVALID_ARG (an archive's view copies and moves through its
   identity, zpf_operation_transfer_ask below). A NULL ask refuses a clash up
   front with ZPFM_ERR_EXISTS unless REPLACE is given (zpfm.h's copy
   contract).
   ask runs on the operation's thread; "to all" answers are the frontend's to
   keep (zpfm_replace.h). */
#define ZPF_TRANSFER_ASK_ABI_VERSION INT64_C(2)
#define ZPF_TRANSFER_REPLACE_ITEM INT64_C(1)
#define ZPF_TRANSFER_SKIP_ITEM INT64_C(2)
#define ZPF_TRANSFER_RENAME_ITEM INT64_C(3)
typedef struct ZpfTransferCollision {
  int64_t struct_size;
  const char *existing; /* the file already there */
  const char *incoming; /* the file being copied or moved */
  int64_t existing_size, incoming_size; /* bytes, -1 unknown */
  int64_t existing_time, incoming_time; /* modification, seconds since the epoch */
  int64_t times_known; /* 1 when both times are known */
} ZpfTransferCollision;
/* Returns one of the answers above, or a negative result that stops the
   operation (ZPFM_ERR_ABORTED for Cancel). */
typedef int64_t (*ZpfTransferAskFn)(void *user, const ZpfTransferCollision *collision);
int64_t zpf_transfer_ask_abi_version(void);
int64_t zpf_transfer_ask(const char *source, const char *destination, const char *const *items,
    int64_t count, int64_t flags, int64_t flat, const ZpfmUpdateCallbacks *callbacks,
    ZpfTransferAskFn ask, void *user);
/* zpf_operation_mutation_transfer (zpfm_operation_mutation.h) asking the same
   question. Between filesystem folders it is zpf_transfer_ask's flat transfer.
   A copy or move out of an archive view into a filesystem folder asks as
   upstream's extraction asks (AskOverwrite): each file that meets an existing
   name, with both sizes and times (a folder has size -1); incoming is the
   item's path relative to the destination. A file replaces an empty folder; a
   folder that meets a file is listed ("Cannot create folder : <path>") and the
   rest goes on. A move that skipped an item deletes no member: it lists the
   item (ZPFM_UPDATE_INPUT_SKIPPED, ZPFM_ERR_EXISTS) and returns
   ZPFM_COMPLETED_SOURCES_RETAINED. An archive destination asks nothing (a
   clash there is ZPFM_ERR_EXISTS up front). */
int64_t zpf_operation_transfer_ask(const ZpfOperationIdentity *source, const char *source_directory,
    const ZpfOperationIdentity *destination, const char *destination_directory,
    const char *const *items, int64_t count, int64_t flags, const ZpfmUpdateCallbacks *callbacks,
    ZpfTransferAskFn ask, void *user);
#ifdef __cplusplus
}
#endif
#endif
