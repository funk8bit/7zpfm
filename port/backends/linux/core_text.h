/*
 * A text the C interface gives in the buffer convention (zpfm_text.h), read
 * at the size the engine says it needs, on standard strings: the one place
 * every Linux frontend reads one (frontend_text_check). Each frontend
 * converts to its own strings (Qt's in backends/qt/engine_text.h).
 * Header-only: Qt's dialog libraries compile it without the engine.
 */
#ifndef ZPF_LINUX_CORE_TEXT_H
#define ZPF_LINUX_CORE_TEXT_H

#include "../../abi/zpfm.h"
#include "../../abi/text/zpfm_text.h"
#include <cstdint>
#include <cstring>
#include <new>
#include <string>
#include <vector>

// fill(out, capacity) sizes the text with no buffer, then fills one of that
// size; sized again when the text changed in between (text read from disk
// can). Empty when there is none or it fails. With result, the engine's
// failure is put there (ZPFM_OK otherwise); without it, the engine running
// out of memory throws std::bad_alloc, as a string that cannot be made does,
// so an operation's callback stops as out of memory.
template <typename Fill> std::string zpfSizedString(Fill fill, int64_t *result = nullptr) {
  const auto failed = [result](int64_t r) {
    if (!result && r == ZPFM_ERR_NO_MEM)
      throw std::bad_alloc();
    if (result)
      *result = r;
    return std::string();
  };
  if (result)
    *result = ZPFM_OK;
  for (int attempt = 0; attempt < 4; ++attempt) {
    const int64_t size = fill(static_cast<char *>(nullptr), int64_t(0));
    if (size < 0)
      return failed(size);
    if (size <= 1)
      return {};
    std::string out;
    // A size a string cannot hold is out of memory, not a narrowed one.
    if (uint64_t(size) > out.max_size())
      throw std::bad_alloc();
    out.assign(size_t(size), '\0');
    const int64_t filled = fill(&out[0], size);
    if (filled == size) {
      out.resize(std::strlen(out.c_str()));
      return out;
    }
    if (filled < 0)
      return failed(filled);
  }
  return failed(ZPFM_ERR_INTERNAL);
}

// A text in the length convention (zpf_archive_final_path's, zpf_archive_name's,
// zpf_archive_get_comment's: the length without its NUL, the text written once
// the room exceeds it), read as zpfSizedString reads one.
template <typename Fill> std::string zpfLengthString(Fill fill, int64_t *result = nullptr) {
  return zpfSizedString(
      [&](char *out, int64_t capacity) {
        const int64_t length = fill(out, capacity);
        return length < 0 ? length : length + 1;
      },
      result);
}

// Texts the C interface gives one after another, each ending in NUL, with
// their number (zpf_system_languages' convention), which zpfSizedString would
// end at the first NUL: fill(out, capacity, &count) sizes them with no buffer,
// then fills one of that size. The engine's failure at either call is put in
// *result, with no texts (ZPFM_OK otherwise); the engine running out of memory
// throws std::bad_alloc, as a string that cannot be made does.
template <typename Fill> std::vector<std::string> zpfSizedTexts(Fill fill, int64_t *result) {
  std::vector<std::string> texts;
  std::string all;
  int64_t count = 0;
  int64_t size = fill(static_cast<char *>(nullptr), int64_t(0), &count);
  if (size > 0) {
    // A size a string cannot hold is out of memory, not a narrowed one.
    if (uint64_t(size) > all.max_size())
      throw std::bad_alloc();
    all.assign(size_t(size), '\0');
    const int64_t filled = fill(&all[0], size, &count);
    // Texts that changed in between are not the ones sized.
    size = filled < 0 || filled == size ? filled : ZPFM_ERR_INTERNAL;
  }
  if (size == ZPFM_ERR_NO_MEM)
    throw std::bad_alloc();
  *result = size < 0 ? size : ZPFM_OK;
  for (size_t at = 0; size > 0 && count-- > 0 && at < all.size(); at += texts.back().size() + 1)
    texts.emplace_back(all.c_str() + at);
  return texts;
}

// Text the core words through lookup (the frontend's catalogue): fn(args...,
// lookup, user, out, capacity), read as zpfSizedString reads.
template <typename Fn, typename... Args>
std::string zpfCoreString(ZpfTextLookup lookup, void *user, Fn fn, Args... args) {
  return zpfSizedString(
      [&](char *out, int64_t capacity) { return fn(args..., lookup, user, out, capacity); });
}

#endif
