#pragma once
#include "../ops/zpf_folder.h"
#include <string>
std::string zpf_property_name(PROPID id, const wchar_t *custom);
ZpfmResult zpf_sort_property(ZpfmFolder *, PROPID, int64_t stateId, int64_t ascending, int64_t raw);
int64_t zpf_fs_metadata_scan(ZpfmFolder *, int64_t, const ZpfmReadCallbacks *);
