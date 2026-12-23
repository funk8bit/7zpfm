/* Internal static flat C read-operation extension. Frozen public ABI unchanged. */
#ifndef ZPFM_OPERATION_READ_H
#define ZPFM_OPERATION_READ_H
#include "zpfm_operation_identity.h"
#include "../extract/zpfm_extract_run.h"
#include "../text/zpfm_text.h"
#ifdef __cplusplus
extern "C" {
#endif
#define ZPF_OPERATION_READ_ABI_VERSION INT64_C(1)
int64_t zpf_operation_read_abi_version(void);
/* Selection uses NAME values from this exact folder (relative paths for Flat).
   NULL items with count 0 means all; otherwise count must be positive. The
   entire selection is staged/validated before output publication. Existing
   extract collision/path policies apply. Earlier published files can remain
   if a later collision/cancellation fails. Source archives are never mutated.
   Every operation on an identity starts with the password its level keeps
   (zpfm_operation_identity.h), as upstream's start with the folder link's: the
   archive's open and its items are answered with it before anyone is asked;
   a password the options give is used for the items instead. One asked for
   during the operation serves it only, except for a scratch copy and an
   entered archive (below). */
int64_t zpf_operation_read_extract(const ZpfOperationIdentity *,
    const char *const *items, int64_t count, const char *destination,
    const ZpfExtractOptions *, const ZpfmUpdateCallbacks *);
/* As zpf_operation_read_extract, into the folder an Extract names: destination
   (absolute) is made first, as zpf_extract_destination_make makes it (the
   folders that exist taken through links, missing ones made without), and
   leaf beneath it when not NULL (a folder name the operation derived, which a
   link never stands in for). Messages name the folder as it was named, and
   root-folder elimination compares that name, as upstream compares its output
   folder's. A folder that cannot be made is reported in upstream's words. */
int64_t zpf_operation_read_extract_into(const ZpfOperationIdentity *,
    const char *const *items, int64_t count, const char *destination, const char *leaf,
    const ZpfExtractOptions *, const ZpfmUpdateCallbacks *);
/* As zpf_operation_read_extract, for a scratch copy that can be made again
   from the archive, such as the copy Open, View or Edit hands to another
   program. Success does not wait for the destination's filesystem to write
   the data; zpf_operation_read_extract does. Opening an item: a password
   asked for it that worked becomes the level's kept password, as upstream's
   OpenItemInArchive keeps it. The copy is one file: a name the folder holds
   twice is refused (ZPFM_ERR_DUPLICATE_NAME), and so is a folder
   (ZPFM_ERR_NOT_REGULAR), before anything is extracted. */
int64_t zpf_operation_read_extract_scratch(const ZpfOperationIdentity *,
    const char *const *items, int64_t count, const char *destination,
    const ZpfExtractOptions *, const ZpfmUpdateCallbacks *);
/* method is "Test" or an engine hash name. Test uses the chosen handler's
   integrity operation and goes on past failing items, as upstream does; the
   result is then the first failure. Hashes consume its extracted bytes.
   Reports are held until success and final source validation. Password
   retries precede writes.
   No callback or password is retained after this synchronous call. */
int64_t zpf_operation_read_verify(const ZpfOperationIdentity *,
    const char *const *items, int64_t count, const char *method,
    const ZpfmReadCallbacks *, void *user, void (*report)(void *, const char *));
/* Additive text-capable variant. Same retained selection and source guards;
   lookup follows the synchronous, application-template-only text contract. */
int64_t zpf_operation_read_verify_text(const ZpfOperationIdentity *,
    const char *const *items, int64_t count, const char *method,
    const ZpfmReadCallbacks *, void *user, void (*report)(void *, const char *),
    ZpfTextLookup lookup, void *text_user);
/* Enter a regular selected member as an archive. format must be non-NULL;
   empty explicitly requests automatic opening of this member, otherwise only
   the chosen type/parser is used. Regular sibling files are staged privately
   for nested volume discovery; every byte remains bound to the parent identity.
   out owns the nested identity independently of the original context. A
   password asked for the member that worked becomes the parent level's kept
   password, as for a scratch copy; the nested level keeps the one its own
   open was given. */
int64_t zpf_operation_read_enter(const ZpfOperationIdentity *, const char *member,
    const char *format, const ZpfmReadCallbacks *, ZpfOperationIdentity **out);
#ifdef __cplusplus
}
#endif
#endif
