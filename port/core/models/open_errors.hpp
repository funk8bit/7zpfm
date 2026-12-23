#pragma once
// Archive open errors and warnings, worded as upstream's file manager words
// them: OpenResult_GUI (ExtractCallback.cpp) for Extract and Test, and the
// level that did not open, from GetFolderError (FileFolderPluginOpen.cpp), for
// a panel. The levels are read through IGetFolderArcProps, as upstream reads
// them for a panel.
#include "text.hpp"
#include <cstdint>
#include <string>
#include <vector>
struct IFolderFolder;
namespace zpf {
// One level of an archive chain. The last level is the one that did not open
// (upstream's NonOpen level); it has no type.
struct ArcLevel {
  std::string path, type, errorType, error, warning;
  uint32_t errorFlags = 0, warningFlags = 0;
};
std::vector<ArcLevel> arc_levels(IFolderFolder *folder);
// The size the archive takes on disk, every volume of it, as its outermost
// level gives it (the total of a set, or its own size); 0 when unknown.
uint64_t arc_physical_size(IFolderFolder *folder);
// Upstream's report for one archive named name, or empty when it opened
// cleanly. opened is false when the archive did not open as an archive;
// encrypted, when that was after a password was asked (PasswordWasAsked).
std::string open_result_text(const std::vector<ArcLevel> &levels, const std::string &name, bool opened,
                             const Text &t, bool encrypted = false);
// What the report counts as: UNEXPECTED_END or DATA, NO_FORMAT when not opened.
int64_t open_result_reason(const std::vector<ArcLevel> &levels, bool opened);
// The level that did not open, as a panel shows it, or empty.
std::string non_open_text(const std::vector<ArcLevel> &levels, const Text &t);
} // namespace zpf
