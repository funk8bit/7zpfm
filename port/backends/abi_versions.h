/* The interface versions both frontends are written against. The engine and
   the frontends link into one executable per platform, so the versions are
   checked when a frontend compiles (Qt: engine_link.cpp; Swift: the CZpfm
   module). A version change in port/abi updates this list together with
   both frontends. The Linux seams (port/abi/linux/) are not listed: only
   the Linux frontends are written against them, and the Swift module leaves
   them out. */
#ifndef ZPF_FRONTEND_ABI_VERSIONS_H
#define ZPF_FRONTEND_ABI_VERSIONS_H

#include "../abi/archive/zpfm_archive.h"
#include "../abi/archive/zpfm_memory.h"
#include "../abi/archive/zpfm_open.h"
#include "../abi/archive/zpfm_operation_identity.h"
#include "../abi/archive/zpfm_operation_mutation.h"
#include "../abi/archive/zpfm_operation_read.h"
#include "../abi/archive/zpfm_password_retry.h"
#include "../abi/checksum/zpfm_checksum.h"
#include "../abi/display/zpfm_display.h"
#include "../abi/display/zpfm_selection_type.h"
#include "../abi/display/zpfm_taskbar.h"
#include "../abi/display/zpfm_view.h"
#include "../abi/extract/zpfm_extract_run.h"
#include "../abi/flat/zpfm_flat.h"
#include "../abi/launch/zpfm_cli.h"
#include "../abi/launch/zpfm_external.h"
#include "../abi/launch/zpfm_open_safety.h"
#include "../abi/link/zpfm_link.h"
#include "../abi/metadata/zpfm_metadata.h"
#include "../abi/naming/zpfm_naming.h"
#include "../abi/navigation/zpfm_navigation.h"
#include "../abi/options/zpfm_options.h"
#include "../abi/parts/zpfm_file_parts.h"
#include "../abi/places/zpfm_places.h"
#include "../abi/scratch/zpfm_scratch.h"
#include "../abi/text/zpfm_language.h"
#include "../abi/text/zpfm_text.h"
#include "../abi/transfer/zpfm_transfer_ask.h"
#include "../abi/transfer/zpfm_transfer_run.h"
#include "../abi/transfer/zpfm_transfer_target.h"
#include "../abi/trash/zpfm_trash.h"
#include "../abi/tree/zpfm_tree.h"
#include "../abi/zpfm.h"

#ifdef __cplusplus
#define ZPF_EXPECT_VERSION(name, value) static_assert((name) == (value), #name " changed")
#else
#define ZPF_EXPECT_VERSION(name, value) _Static_assert((name) == (value), #name " changed")
#endif

ZPF_EXPECT_VERSION(ZPF_ARCHIVE_ABI_VERSION, 1);
ZPF_EXPECT_VERSION(ZPF_ARCHIVE_POLICY_ABI_VERSION, 1);
ZPF_EXPECT_VERSION(ZPF_MEMORY_ABI_VERSION, 1);
ZPF_EXPECT_VERSION(ZPF_OPEN_ABI_VERSION, 1);
ZPF_EXPECT_VERSION(ZPF_OPERATION_IDENTITY_ABI_VERSION, 4);
ZPF_EXPECT_VERSION(ZPF_OPERATION_MUTATION_ABI_VERSION, 5);
ZPF_EXPECT_VERSION(ZPF_OPERATION_READ_ABI_VERSION, 1);
ZPF_EXPECT_VERSION(ZPF_PASSWORD_RETRY_ABI_VERSION, 3);
ZPF_EXPECT_VERSION(ZPF_CHECKSUM_ABI_VERSION, 2);
ZPF_EXPECT_VERSION(ZPF_DISPLAY_ABI_VERSION, 1);
ZPF_EXPECT_VERSION(ZPF_SELECTION_TYPE_ABI_VERSION, 1);
ZPF_EXPECT_VERSION(ZPF_TASKBAR_ABI_VERSION, 1);
ZPF_EXPECT_VERSION(ZPF_VIEW_ABI_VERSION, 1);
ZPF_EXPECT_VERSION(ZPF_EXTRACT_RUN_ABI_VERSION, 2);
ZPF_EXPECT_VERSION(ZPF_FLAT_ABI_VERSION, 1);
ZPF_EXPECT_VERSION(ZPF_OPEN_SAFETY_ABI_VERSION, 3);
ZPF_EXPECT_VERSION(ZPF_CLI_ABI_VERSION, 1);
ZPF_EXPECT_VERSION(ZPF_EXTERNAL_ABI_VERSION, 1);
ZPF_EXPECT_VERSION(ZPF_LINK_ABI_VERSION, 1);
ZPF_EXPECT_VERSION(ZPF_METADATA_ABI_VERSION, 2);
ZPF_EXPECT_VERSION(ZPF_NAMING_ABI_VERSION, 2);
ZPF_EXPECT_VERSION(ZPF_NAVIGATION_ABI_VERSION, 3);
ZPF_EXPECT_VERSION(ZPF_OPTIONS_ABI_VERSION, 1);
ZPF_EXPECT_VERSION(ZPF_FILE_PARTS_ABI_VERSION, 1);
ZPF_EXPECT_VERSION(ZPF_PLACES_ABI_VERSION, 1);
ZPF_EXPECT_VERSION(ZPF_SCRATCH_ABI_VERSION, 1);
ZPF_EXPECT_VERSION(ZPF_TEXT_ABI_VERSION, 3);
ZPF_EXPECT_VERSION(ZPF_LANGUAGE_ABI_VERSION, 1);
ZPF_EXPECT_VERSION(ZPF_TRANSFER_ASK_ABI_VERSION, 2);
ZPF_EXPECT_VERSION(ZPF_TRANSFER_TARGET_ABI_VERSION, 3);
ZPF_EXPECT_VERSION(ZPF_TRASH_ABI_VERSION, 1);
ZPF_EXPECT_VERSION(ZPF_TREE_ABI_VERSION, 1);
ZPF_EXPECT_VERSION(ZPFM_ABI_VERSION, 2);

#endif
