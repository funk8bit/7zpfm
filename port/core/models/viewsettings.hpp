// Internal ViewSettings codec. Native property ids, not presentation ABI ids.
#pragma once
#include <cstdint>
#include <vector>
namespace NZpfm {
namespace NViewSettings {
using Bytes = std::vector<unsigned char>;
struct Column {
  uint32_t id;
  bool visible;
  uint32_t width;
};
struct Columns {
  uint32_t sort = 0;
  bool ascending = true;
  bool loaded = false;
  std::vector<Column> items;
};
struct Position {
  int32_t left = 0, top = 0, right = 0, bottom = 0;
  bool maximized = false;
};
struct Panels {
  uint32_t count = 1, current = 0, splitter = 0;
};
struct ListMode {
  uint32_t panel[2] = {3, 3};
};
Columns DecodeColumns(const Bytes &);
// Exact-size validation; failed reads leave the caller's geometry untouched.
bool DecodePosition(const Bytes &, Position &);
bool DecodePanels(const Bytes &, Panels &);
Bytes Encode(const Columns &);
Bytes Encode(const Position &);
Bytes Encode(const Panels &);
uint32_t Encode(const ListMode &);
ListMode DecodeListMode(uint32_t);
// Read-only loads: never migrate, repair or rewrite unknown versions. Status is
// the settings-store status; Columns.loaded separately reports header validity.
int64_t LoadColumns(const char *typeId, Columns &);
int64_t SaveColumns(const char *typeId, const Columns &); // explicit v1 replacement
int64_t LoadPosition(Position &);
int64_t SavePosition(const Position &);
int64_t LoadPanels(Panels &);
int64_t SavePanels(const Panels &);
int64_t LoadListMode(ListMode &);
int64_t SaveListMode(const ListMode &);
int64_t LoadToolbars(uint32_t &);
int64_t SaveToolbars(uint32_t);
} // namespace NViewSettings
} // namespace NZpfm
