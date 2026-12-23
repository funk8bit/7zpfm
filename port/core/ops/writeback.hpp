// An edited file written back as an archive member (operation_mutation_zpfm.cpp),
// for another program's copy (external_zpfm.cpp), whose staging changed its
// mode.
#pragma once
#include "../../abi/archive/zpfm_operation_mutation.h"
#include <sys/types.h>

namespace zpf {
// zpf_operation_mutation_writeback, the member taking the file's rwx bits
// less added and with removed: what staging changed is undone.
int64_t mutation_writeback(const ZpfOperationIdentity *id, const char *name, const char *file, mode_t added,
                           mode_t removed, const ZpfmUpdateCallbacks *cb);
} // namespace zpf
