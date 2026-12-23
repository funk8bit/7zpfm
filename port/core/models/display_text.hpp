// How upstream's panel shows sizes and times, for the core's list cells
// (metadata_zpfm.cpp), Properties (properties_zpfm.cpp) and the panels.
#pragma once
#include <cstdint>
#include <string>
namespace zpf {
// Upstream's IsSizeProp (PanelListNotify.cpp): a value shown with its digits
// grouped (ConvertSizeToString).
bool size_prop(uint32_t id);
// A FILETIME as upstream's ConvertPropertyToShortString2 words it: at level
// (kTimestampPrintLevel_*), capped by the value's precision, a tail outside
// 0 to 99 being none; in UTC with 'Z', or in local time at that instant.
// Empty for a zero time. Out of memory is thrown.
std::string time_text(uint64_t ticks, int64_t precision, int64_t tail, int level, bool utc);
// time_text written into text, which has room for 64 bytes, with its NUL:
// its length. Allocates nothing.
size_t time_text(uint64_t ticks, int64_t precision, int64_t tail, int level, bool utc, char *text) noexcept;
} // namespace zpf
