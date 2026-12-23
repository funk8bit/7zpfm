#include "text.hpp"
// Portable column records, keyed by the actual provider type, never the path.
#include "../ops/zpf_folder.h"
#include "zpfm_kv.hpp"
#include "../../../vendor/7zip/CPP/Windows/PropVariant.h"
#include "../../../vendor/7zip/CPP/7zip/PropID.h"
#include "../../../vendor/7zip/CPP/Common/UTFConvert.h"
#include "../os/ustring_text.hpp"
#include <sstream>
#include <set>
#include <string>
#include <new>

static int64_t keyFor(ZpfmFolder *f, std::string &key) {
  if (!f || !f->Ctx || !f->Folder)
    return ZPFM_ERR_INVALID_ARG;
  NWindows::NCOM::CPropVariant p;
  HRESULT hr = f->Folder->GetFolderProperty(kpidType, &p);
  if (hr != S_OK)
    return zpf_map_hresult(hr);
  if (p.vt != VT_BSTR || !p.bstrVal)
    return ZPFM_ERR_NOT_SUPPORTED;
  UString u;
  u.SetFromBstr(p.bstrVal);
  const std::string type = zpf::utf8(u);
  // Hex avoids slash/newline/key-delimiter ambiguity, including non-ASCII type ids.
  key = "FM/ColumnsV1/";
  const char hex[] = "0123456789abcdef";
  for (size_t i = 0; i < type.size(); ++i) {
    unsigned char c = type[i];
    key += hex[c >> 4];
    key += hex[c & 15];
  }
  return ZPFM_OK;
}
static bool valid(const ZpfmColumnState *c, int64_t n) {
  if (!c || n < 1 || n > 256 || c[0].id != 1 || c[0].visible != 1)
    return false;
  std::set<int64_t> ids;
  for (int64_t i = 0; i < n; ++i)
    if (c[i].id <= 0 || !ids.insert(c[i].id).second || (c[i].visible != 0 && c[i].visible != 1) ||
        c[i].width < 1 || c[i].width > 32768)
      return false;
  return true;
}
#define API extern "C" __attribute__((visibility("default")))
API int64_t zpfm_folder_columns_load(ZpfmFolder *f, ZpfmColumnState *c, int64_t cap, int64_t *count) {
  ZpfCtxUse use(f);
  if (!count || cap < 0 || (!c && cap != 0))
    return ZPFM_ERR_INVALID_ARG;
  *count = 0;
  return zpf::entry([&]() -> int64_t {
    std::string key;
    int64_t r = keyFor(f, key);
    if (r)
      return r;
    AString value;
    int read = NZpfm::NKv::Read_String(key.c_str(), value);
    if (read == 1)
      return ZPFM_OK;
    if (read < 0)
      return NZpfm::NKv::Result(read);
    std::istringstream in(value.Ptr());
    int version;
    int64_t n;
    if (!(in >> version >> n) || version != 1 || n < 1 || n > 256)
      return ZPFM_ERR_DATA;
    std::vector<ZpfmColumnState> rows(n);
    for (auto &row : rows)
      if (!(in >> row.id >> row.visible >> row.width))
        return ZPFM_ERR_DATA;
    in >> std::ws;
    if (!in.eof() || !valid(rows.data(), n))
      return ZPFM_ERR_DATA;
    *count = n;
    if (!c && cap == 0)
      return ZPFM_OK;
    if (cap < n)
      return ZPFM_ERR_INVALID_ARG;
    for (int64_t i = 0; i < n; ++i)
      c[i] = rows[i];
    return ZPFM_OK;
  });
}
API int64_t zpfm_folder_columns_save(ZpfmFolder *f, const ZpfmColumnState *c, int64_t n) {
  ZpfCtxUse use(f);
  return zpf::entry([&]() -> int64_t {
    if (!valid(c, n))
      return ZPFM_ERR_INVALID_ARG;
    std::string key;
    int64_t r = keyFor(f, key);
    if (r)
      return r;
    std::ostringstream out;
    out << "1 " << n;
    for (int64_t i = 0; i < n; ++i)
      out << ' ' << c[i].id << ' ' << c[i].visible << ' ' << c[i].width;
    if (const int failure = NZpfm::NKv::Write_String(key.c_str(), AString(out.str().c_str()))) {
      f->Ctx->MessageSource = ZPF_TEXT("Column settings could not be saved");
      f->Ctx->MessageHasArgument = false;
      f->Ctx->MessageArgument.Empty();
      f->Ctx->Message = f->Ctx->MessageSource;
      return NZpfm::NKv::Result(failure);
    }
    f->Ctx->Message.Empty();
    return ZPFM_OK;
  });
}
