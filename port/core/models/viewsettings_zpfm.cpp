#define ZPFM_API __attribute__((visibility("default")))
#include "viewsettings.hpp"
#include "../../abi/zpfm_layout.h"
#include "../../abi/zpfm_settings.h"
#include "zpfm_kv.hpp"
#include "../ops/exception_barrier.hpp"
#include <new>
#include <string>
#include <stdexcept>
namespace NZpfm {
namespace NViewSettings {
namespace {
uint32_t get(const Bytes &b, size_t p) {
  return uint32_t(b[p]) | uint32_t(b[p + 1]) << 8 | uint32_t(b[p + 2]) << 16 | uint32_t(b[p + 3]) << 24;
}
void put(Bytes &b, uint32_t v) {
  for (unsigned i = 0; i < 4; ++i)
    b.push_back(static_cast<unsigned char>(v >> (8 * i)));
}
int32_t signed32(uint32_t v) {
  return v <= INT32_MAX ? int32_t(v) : int32_t(int64_t(v) - 0x100000000LL);
}
int64_t load(const char *key, Bytes &b) {
  ZpfmSetting v = {};
  Bytes read(256);
  auto r = zpfm_settings_get(key, ZPFM_SETTING_BLOB, &v, reinterpret_cast<char *>(read.data()),
                             int64_t(read.size()));
  if (r > 0) {
    read.resize(size_t(r));
    r = zpfm_settings_get(key, ZPFM_SETTING_BLOB, &v, reinterpret_cast<char *>(read.data()), r);
  }
  if (r)
    return r > 0 ? ZPFM_ERR_INTERNAL : r; // the value cannot grow between the two reads
  read.resize(size_t(v.size));
  if (!read.empty())
    b.swap(read);
  return ZPFM_OK;
}
int64_t save(const char *key, const Bytes &b) {
  ZpfmSetting v = {};
  v.bytes = b.data();
  v.size = b.size();
  return zpfm_settings_set(key, ZPFM_SETTING_BLOB, &v);
}
int64_t save32(const char *key, uint32_t n) {
  ZpfmSetting v = {};
  v.number = n;
  return zpfm_settings_set(key, ZPFM_SETTING_U32, &v);
}
} // namespace
Columns DecodeColumns(const Bytes &b) {
  Columns c;
  if (b.size() < 12 || get(b, 0) != 1)
    return c;
  c.sort = get(b, 4);
  c.ascending = get(b, 8) != 0;
  c.loaded = true;
  if ((b.size() - 12) % 12 || b.size() - 12 > 12000)
    return c;
  c.items.reserve((b.size() - 12) / 12);
  for (size_t p = 12; p < b.size(); p += 12)
    c.items.push_back({get(b, p), get(b, p + 4) != 0, get(b, p + 8)});
  return c;
}
bool DecodePosition(const Bytes &b, Position &v) {
  if (b.size() != 20)
    return false;
  v.left = signed32(get(b, 0));
  v.top = signed32(get(b, 4));
  v.right = signed32(get(b, 8));
  v.bottom = signed32(get(b, 12));
  v.maximized = get(b, 16) != 0;
  return true;
}
bool DecodePanels(const Bytes &b, Panels &v) {
  if (b.size() != 12)
    return false;
  v.count = get(b, 0);
  v.current = get(b, 4);
  v.splitter = get(b, 8);
  return true;
}
Bytes Encode(const Columns &c) {
  // Upstream's 1000-record limit is read-side only, not a writer restriction.
  if (c.items.size() > (UINT32_MAX - 12) / 12)
    throw std::length_error("Columns blob");
  Bytes b;
  b.reserve(12 + 12 * c.items.size());
  put(b, 1);
  put(b, c.sort);
  put(b, c.ascending);
  for (const auto &v : c.items) {
    put(b, v.id);
    put(b, v.visible);
    put(b, v.width);
  }
  return b;
}
Bytes Encode(const Position &v) {
  Bytes b;
  put(b, uint32_t(v.left));
  put(b, uint32_t(v.top));
  put(b, uint32_t(v.right));
  put(b, uint32_t(v.bottom));
  put(b, v.maximized);
  return b;
}
Bytes Encode(const Panels &v) {
  Bytes b;
  put(b, v.count);
  put(b, v.current);
  put(b, v.splitter);
  return b;
}
uint32_t Encode(const ListMode &v) {
  return (v.panel[0] & 255) | (v.panel[1] & 255) << 8;
}
ListMode DecodeListMode(uint32_t n) {
  ListMode v;
  v.panel[0] = n & 255;
  v.panel[1] = (n >> 8) & 255;
  return v;
}
int64_t LoadColumns(const char *id, Columns &v) {
  v = Columns{};
  if (!id || !*id)
    return ZPFM_ERR_NOT_FOUND;
  Bytes b;
  auto r = load((std::string("FM/Columns/") + id).c_str(), b);
  if (!r)
    v = DecodeColumns(b);
  return r;
}
int64_t SaveColumns(const char *id, const Columns &v) {
  if (!id || !*id)
    return ZPFM_ERR_INVALID_ARG;
  return save((std::string("FM/Columns/") + id).c_str(), Encode(v));
}
int64_t LoadPosition(Position &v) {
  Bytes b;
  auto r = load("FM/Position", b);
  return r ? r : DecodePosition(b, v) ? ZPFM_OK : ZPFM_ERR_DATA;
}
int64_t SavePosition(const Position &v) {
  return save("FM/Position", Encode(v));
}
int64_t LoadPanels(Panels &v) {
  Bytes b;
  auto r = load("FM/Panels", b);
  return r ? r : DecodePanels(b, v) ? ZPFM_OK : ZPFM_ERR_DATA;
}
int64_t SavePanels(const Panels &v) {
  return save("FM/Panels", Encode(v));
}
int64_t LoadListMode(ListMode &v) {
  v = ListMode{};
  ZpfmSetting s = {};
  auto r = zpfm_settings_get("FM/ListMode", ZPFM_SETTING_U32, &s, nullptr, 0);
  if (!r)
    v = DecodeListMode(uint32_t(s.number));
  return r;
}
int64_t SaveListMode(const ListMode &v) {
  return save32("FM/ListMode", Encode(v));
}
int64_t LoadToolbars(uint32_t &v) {
  v = 0x8000000d;
  ZpfmSetting s = {};
  auto r = zpfm_settings_get("FM/Toolbars", ZPFM_SETTING_U32, &s, nullptr, 0);
  if (!r)
    v = uint32_t(s.number);
  return r;
}
int64_t SaveToolbars(uint32_t v) {
  return save32("FM/Toolbars", v);
}
} // namespace NViewSettings
} // namespace NZpfm

int64_t zpfm_layout_load(ZpfmLayout *out) {
  return zpf::entry([&]() -> int64_t {
    using namespace NZpfm::NViewSettings;
    if (!out)
      return ZPFM_ERR_INVALID_ARG;
    *out = {};
    out->panels = 1;
    Position p;
    Panels v;
    auto pr = LoadPosition(p), vr = LoadPanels(v);
    if (!pr) {
      out->position_defined = 1;
      out->left = p.left;
      out->top = p.top;
      out->right = p.right;
      out->bottom = p.bottom;
      out->maximized = p.maximized;
    }
    if (!vr) {
      out->panels_defined = 1;
      out->panels = v.count >= 1 && v.count <= 2 ? v.count : 1;
      out->current = v.current < 2 ? v.current : 0;
      // FM casts the unsigned persisted position to a signed native int.
      out->splitter = v.splitter <= INT32_MAX ? v.splitter : int64_t(v.splitter) - 0x100000000LL;
    }
    // A layout that cannot be read is the default one.
    for (auto r : {pr, vr}) {
      r = NZpfm::NKv::DefaultResult(r);
      if (r && r != ZPFM_ERR_NOT_FOUND && r != ZPFM_ERR_DATA)
        return r;
    }
    return ZPFM_OK;
  });
}
int64_t zpfm_layout_save(const ZpfmLayout *v) {
  return zpf::entry([&]() -> int64_t {
    using namespace NZpfm::NViewSettings;
    if (!v || v->panels < 1 || v->panels > 2 || v->current < 0 || v->current > 1 || v->splitter < INT32_MIN ||
        v->splitter > INT32_MAX)
      return ZPFM_ERR_INVALID_ARG;
    for (auto n : {v->left, v->top, v->right, v->bottom})
      if (n < INT32_MIN || n > INT32_MAX)
        return ZPFM_ERR_INVALID_ARG;
    auto r = SavePosition(
        {int32_t(v->left), int32_t(v->top), int32_t(v->right), int32_t(v->bottom), v->maximized != 0});
    return r ? r : SavePanels({uint32_t(v->panels), uint32_t(v->current), uint32_t(v->splitter)});
  });
}
