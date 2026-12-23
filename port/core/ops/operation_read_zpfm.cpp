// Read operations on a retained archive (zpfm_operation_read.h): share the
// existing integrity callbacks, archive-name validation, staging and
// descriptor-confined destination writer (operation_parts.hpp).
#include "operation_parts.hpp"
#include "../os/os_edge.hpp"
#include "../../abi/archive/zpfm_open.h"
#include "../../abi/archive/zpfm_operation_mutation.h"
#include "../os/system_result.hpp"
#include "exception_barrier.hpp"
#include "operation_end.hpp"
#include "../models/text.hpp"
using namespace zpf_parts;
namespace {
struct RetainedRead {
  const ZpfOperationIdentity &identity;
  const ZpfmUpdateCallbacks *original;
  // Out of memory met by a guarded callback's check, which can only say stop:
  // the read ends with NO_MEM, never a cancel.
  bool outOfMemory = false;
  // The identity's check (ZpfOperationIdentity::check), kept when it is out
  // of memory.
  int64_t check() noexcept {
    const int64_t now = outOfMemory ? ZPFM_ERR_NO_MEM : identity.check();
    outOfMemory = now == ZPFM_ERR_NO_MEM;
    return now;
  }
  int64_t result(int64_t r) {
    const int64_t now = r == ZPFM_ERR_NO_MEM ? r : check();
    return now ? now : r;
  }
  static int64_t progress(void *p, int64_t a, int64_t b, int64_t c, int64_t d) {
    auto &s = *static_cast<RetainedRead *>(p);
    if (s.check())
      return 1;
    const auto r = s.original && s.original->read.progress
                       ? s.original->read.progress(s.original->read.user, a, b, c, d)
                       : 0;
    return s.check() ? 1 : r;
  }
  static int64_t password(void *p, const char **out) {
    auto &s = *static_cast<RetainedRead *>(p);
    if (const int64_t now = s.check())
      return now;
    const auto r = s.original && s.original->read.password
                       ? s.original->read.password(s.original->read.user, out)
                       : ZPFM_ERR_NOT_SUPPORTED;
    return s.result(r);
  }
  static int64_t event(void *p, int64_t k, const char *path, int64_t r) {
    auto &s = *static_cast<RetainedRead *>(p);
    if (s.check())
      return 1;
    const auto value =
        s.original && s.original->event ? s.original->event(s.original->read.user, k, path, r) : 0;
    return s.check() ? 1 : value;
  }
  ZpfmUpdateCallbacks callbacks() {
    return {sizeof(ZpfmUpdateCallbacks), {sizeof(ZpfmReadCallbacks), this, progress, password}, event};
  }
};
bool readArgs(const ZpfOperationIdentity *id, const char *const *items, int64_t count,
              const ZpfmUpdateCallbacks *cb) {
  return id && count >= 0 && count <= UINT32_MAX && ((items && count > 0) || (!items && !count)) &&
         (!cb || (cb->struct_size == sizeof(*cb) && cb->read.struct_size == sizeof(cb->read)));
}
} // namespace
namespace zpf_parts {
void readCheck(int64_t r) {
  if (r != ZPFM_OK)
    throw r;
}
} // namespace zpf_parts
namespace {
struct ReadSelection {
  std::vector<std::string> names;
  std::vector<const char *> pointers;
  // One item per name: a copy handed to another program is one file, and of
  // two items of one name either could be meant (operations name items, not
  // rows), so such a name is refused, the item named. A folder would give
  // every file in it: refused before anything is extracted
  // (ZPFM_ERR_NOT_REGULAR), for the caller to word.
  bool single = false;
  // Given the open view, before anything is extracted (absolute paths).
  std::function<void(ZpfmFolder *)> opened;
  void select(const ZpfOperationIdentity &id, const char *const *items, int64_t count, ExtractPassword &pw,
              const ZpfmUpdateCallbacks &cb) {
    Context ctx;
    readCheck(zpfm_open(nullptr, &ctx.p));
    ZpfmFolder *f = nullptr;
    int64_t r;
    do {
      r = zpf_operation_identity_reopen(&id, ctx.p, &cb.read, &f);
    } while (r && pw.retryOpen(r));
    readCheck(pw.openResult(r));
    if (items) {
      for (int64_t i = 0; i < count; ++i) {
        if (!items[i])
          throw ZPFM_ERR_INVALID_ARG;
        names.emplace_back(items[i]);
      }
      if (single) {
        const FolderNames listed(f);
        for (const auto &name : names) {
          if (listed.duplicates.count(name)) {
            State state{&cb.read, &cb};
            state.event(ZPFM_UPDATE_ERROR, zpf::archiveShown(name), ZPFM_ERR_DUPLICATE_NAME);
            throw ZPFM_ERR_DUPLICATE_NAME;
          }
          const auto item = listed.index.find(name);
          if (item == listed.index.end())
            continue; // not there: the extraction says so
          ZpfmProp p{};
          readCheck(zpfm_folder_get_item_prop(f, item->second, ZPFM_ITEM_PROP_IS_FOLDER, &p, nullptr, 0));
          if (p.kind == ZPFM_KIND_BOOL && p.v.i64)
            throw ZPFM_ERR_NOT_REGULAR;
        }
      }
    } else {
      int64_t n = 0;
      readCheck(zpfm_folder_get_num_items(f, &n));
      std::string text;
      for (int64_t i = 0; i < n; ++i) {
        ZpfmProp p{};
        readCheck(zpf_item_prop(f, i, ZPFM_ITEM_PROP_NAME, &p, text));
        if (p.kind != ZPFM_KIND_STR)
          throw ZPFM_ERR_DATA;
        names.emplace_back(p.v.str);
      }
    }
    if (opened)
      opened(f);
    if (id.flat && !names.empty()) {
      for (auto &name : names)
        pointers.push_back(name.c_str());
      names = flatNames(id.source.path.c_str(), pointers.data(), pointers.size(), nullptr);
      pointers.clear();
    }
    for (auto &name : names)
      pointers.push_back(name.c_str());
    if (pw.used)
      pw.available = true; // reuse the successful header password for extraction
  }
  // Extraction: stage once inside the destination, for the caller to publish
  // whatever the outcome, which is returned.
  int64_t stageAt(const ZpfOperationIdentity &id, zpf::DestinationStage &out, StagedSelection &staged,
                  std::vector<std::unique_ptr<zpf::DestinationStage>> &passes, ExtractPassword &pw,
                  const ZpfmUpdateCallbacks &cb) {
    if (pointers.empty())
      return ZPFM_OK;
    pw.holding = true;
    for (;;) {
      auto r = transfer(id.source.path.c_str(), out.path.c_str(), pointers.data(), pointers.size(), 0,
                        &cb.read, &cb, id.flat, &id, &staged);
      if (const int64_t now = id.check())
        throw now;
      if (r && pw.retryItems(pw.encrypted, r)) {
        pw.begin();
        out.clear();
        staged.input.clear();
        staged.names.clear();
        staged.twins.clear();
        passes.clear();
        continue;
      }
      // A cancel at the question says nothing more.
      if (pw.stopped) {
        pw.held.clear();
        r = pw.stopped;
      }
      pw.release();
      return r;
    }
  }
};
// Entering a nested archive stages only its member, plus the other parts of a
// multi-volume set when the member is the set's first volume: numbered splits
// (name.001), RAR (name.part1.rar; name.rar with name.r00), and split ZIP
// (name.zip with name.z01). Other siblings are never extracted.
std::string lowerAscii(std::string text) {
  for (auto &c : text)
    if (c >= 'A' && c <= 'Z')
      c = static_cast<char>(c - 'A' + 'a');
  return text;
}
bool digitsOnly(const std::string &text) {
  return !text.empty() && std::all_of(text.begin(), text.end(), [](char c) { return c >= '0' && c <= '9'; });
}
bool numberedOne(const std::string &digits) {
  return digitsOnly(digits) && digits.find_first_not_of('0') == digits.size() - 1 && digits.back() == '1';
}
bool volumePart(const std::string &member, const std::string &other) {
  const auto m = lowerAscii(member), o = lowerAscii(other);
  const auto dot = m.rfind('.');
  if (dot != std::string::npos && numberedOne(m.substr(dot + 1))) {
    const auto prefix = m.substr(0, dot + 1);
    return o.size() >= m.size() && o.compare(0, prefix.size(), prefix) == 0 &&
           digitsOnly(o.substr(prefix.size()));
  }
  const auto part = m.rfind(".part");
  if (part != std::string::npos && m.size() > 4 && m.compare(m.size() - 4, 4, ".rar") == 0 &&
      numberedOne(m.substr(part + 5, m.size() - 4 - part - 5))) {
    const auto prefix = m.substr(0, part + 5);
    return o.size() > prefix.size() + 4 && o.compare(0, prefix.size(), prefix) == 0 &&
           o.compare(o.size() - 4, 4, ".rar") == 0 &&
           digitsOnly(o.substr(prefix.size(), o.size() - 4 - prefix.size()));
  }
  for (const auto &[first, next] :
       {std::pair<std::string, char>{".rar", 'r'}, {".rar", 's'}, {".zip", 'z'}}) {
    if (m.size() <= first.size() || m.compare(m.size() - first.size(), first.size(), first) != 0)
      continue;
    const auto prefix = m.substr(0, m.size() - first.size()) + "." + next;
    if (o.size() >= prefix.size() + 2 && o.compare(0, prefix.size(), prefix) == 0 &&
        digitsOnly(o.substr(prefix.size())))
      return true;
  }
  return false;
}
} // namespace
namespace zpf_parts {
ZpfmUpdateCallbacks readPasswordCallbacks(ExtractPassword &pw) {
  return {sizeof(ZpfmUpdateCallbacks),
          {sizeof(ZpfmReadCallbacks), &pw, ExtractPassword::progress, ExtractPassword::password},
          ExtractPassword::event};
}
} // namespace zpf_parts
namespace {
// A Test or hash of a retained view lists its failures once its last
// password attempt is settled; while it runs, only the item it is at (and an
// archive's name) reaches the progress window.
ZpfmUpdateCallbacks readItemCallbacks(ExtractPassword &pw) {
  auto cb = readPasswordCallbacks(pw);
  cb.event = [](void *p, int64_t k, const char *path, int64_t r) -> int64_t {
    auto &s = *static_cast<ExtractPassword *>(p);
    if ((k != ZPFM_UPDATE_ITEM && k != ZPFM_UPDATE_ARCHIVE) || !s.original || !s.original->event)
      return 0;
    return s.original->event(s.original->read.user, k, path, r);
  };
  return cb;
}
// The level's kept password answers its items' questions first, as
// upstream's operations start with the folder link's (Panel.h CopyTo); a
// password the caller gives (the Extract dialog's) is used instead.
void offerKept(ExtractPassword &pw, const ZpfOperationIdentity &id) {
  std::string known;
  if (!pw.available && id.password && id.password->get(known)) {
    pw.initial.swap(known);
    pw.available = pw.remembered = true;
  }
  zpf::wipe(known);
}
// Opening an item that asked for a password: the answer that worked is kept
// for the level from now on, as upstream's OpenItemInArchive keeps it.
void keepAnswer(const ExtractPassword &pw, const ZpfOperationIdentity &id) {
  if (pw.answered && id.password)
    id.password->set(pw.initial);
}
} // namespace
extern "C" int64_t zpf_operation_read_abi_version(void) {
  return ZPF_OPERATION_READ_ABI_VERSION;
}
namespace zpf_parts {
// A copy out of a view into destination. The engine's own copies (a nested
// archive's private copy, data on its way into another archive) name the
// place the user knows in messages (shown) and are not flushed: only a copy
// the caller keeps must be on disk when it succeeds. With make, destination
// (and leaf beneath it) is made first, as an extraction's folder is
// (makeDestination), and named as it was named.
int64_t readExtract(const ZpfOperationIdentity *id, const char *const *items, int64_t count,
                    const char *destination, const ZpfExtractOptions *options,
                    const ZpfmUpdateCallbacks *callbacks, const std::string &shown, bool flush, bool make,
                    const char *leaf, bool keep, bool single) {
  if (!readArgs(id, items, count, callbacks) || !destination || !validExtractOptions(options))
    return ZPFM_ERR_INVALID_ARG;
  std::lock_guard<std::recursive_mutex> lock(archiveMutationMutex);
  RetainedRead guarded{*id, callbacks};
  try {
    readCheck(guarded.result(ZPFM_OK));
    auto guardcb = guarded.callbacks();
    ExtractPassword pw{&guardcb, options->password ? options->password : "", options->password != nullptr};
    offerKept(pw, *id);
    auto cb = readPasswordCallbacks(pw);
    ReadSelection selection;
    selection.single = single;
    // With absolute paths, what is stored with a leading '/' (the branch the
    // view is in, or the items of its root in it) goes there: asked about
    // before the destination is made, and published apart from the rest.
    const bool absolutes = options->path_mode == 2, inBranch = zpf::archiveBranch(id->directory);
    const auto away = [&](const std::string &name) {
      return absolutes && (inBranch || (id->directory.empty() && zpf::archiveBranch(name)));
    };
    if (absolutes) {
      selection.opened = [&](ZpfmFolder *f) {
        std::vector<UInt32> rows;
        const FolderNames listed(f);
        for (const auto &name : selection.names)
          if (away(name))
            listed.findAll(name, rows); // one not there: the extraction says so
        State asking{&cb.read, &cb};
        askOutside(f, rows, fs::path(destination) / (leaf ? leaf : ""), id->source.path, *options, asking);
      };
      selection.select(*id, items, count, pw, cb);
    }
    const auto made = make ? makeDestination(destination, leaf, &guardcb) : Destination{destination, shown};
    const char *folder = made.walk.c_str();
    ExtractFd root(openOutput(folder, &guardcb));
    if (!absolutes)
      selection.select(*id, items, count, pw, cb);
    if (selection.pointers.empty())
      return guarded.result(ZPFM_OK);
    std::vector<const char *> stored;
    const auto split = std::stable_partition(selection.pointers.begin(), selection.pointers.end(),
                                             [&](const char *name) { return !away(name); });
    stored.assign(split, selection.pointers.end());
    selection.pointers.erase(split, selection.pointers.end());
    // ended: what stopped the first part stops the second.
    bool ended = false;
    const auto run = [&](bool absolute) -> int64_t {
      std::optional<zpf::DestinationStage> made_stage;
      makeStage(made_stage, root.fd, folder, &guardcb);
      auto &stage = *made_stage;
      StagedSelection staged;
      staged.available = stage.available();
      // One more stage holds every pass of twins, each in a folder of its own.
      std::vector<std::unique_ptr<zpf::DestinationStage>> passes;
      staged.nextStage = [&]() -> zpf::DestinationStage & {
        if (passes.empty())
          passes.push_back(std::make_unique<zpf::DestinationStage>(root.fd, folder, &guardcb));
        return *passes.back();
      };
      // The view's own folder from the system's root, as upstream writes it.
      std::string base;
      if (absolute && inBranch && !zpf::archiveWrittenPath(id->directory, false, base))
        return ZPFM_ERR_INVALID_ARG;
      staged.shown = absolute ? "/" + base : made.shown;
      const auto staging = selection.stageAt(*id, stage, staged, passes, pw, cb);
      readCheck(guarded.result(ZPFM_OK));
      ended = staged.stopped != ZPFM_OK || staging == ZPFM_ERR_ABORTED || staged.withheld;
      // Nothing was staged when the selection could not be read at all.
      if (staged.input.empty())
        return guarded.result(staging);
      // A partial file that could not be taken out of the stage: nothing staged
      // is published (transfer_zpfm.cpp, dropPartial).
      if (staged.withheld) {
        State removing{&cb.read, &cb};
        removeStage(stage, removing);
        for (const auto &pass : passes)
          removeStage(*pass, removing);
        return guarded.result(staging);
      }
      // Everything staged is published, as upstream keeps what it extracted.
      // After a cancel nothing more is asked and nothing existing is replaced.
      ZpfExtractOptions publishOptions = *options;
      if (absolutes)
        publishOptions.eliminate_duplicate = 0; // as upstream (Extract.cpp)
      ZpfmUpdateCallbacks quiet = cb;
      if (staging == ZPFM_ERR_ABORTED) {
        publishOptions.overwrite_mode = 2;
        quiet.read.progress = nullptr;
      }
      State state{&quiet.read, &quiet};
      ExtractWriter writer{state, publishOptions, root.fd};
      writer.stageNames.insert(stage.name);
      for (const auto &pass : passes)
        writer.stageNames.insert(pass->name);
      writer.quarantine = operationQuarantine(*id, state);
      std::optional<ExtractFd> system;
      if (absolute) {
        const auto into = makeDestination("/" + base, nullptr, &guardcb);
        system.emplace(openOutput(into.walk, &guardcb));
        writer.absolute = true;
        writer.followed = into.walk != into.shown;
      }
      writer.publish(stage.fd, staged.input.lexically_relative(stage.path), staged.names,
                     absolute ? system->fd : root.fd,
                     absolute             ? "/"
                     : made.shown.empty() ? folder
                                          : made.shown.c_str(),
                     staged.twins, base);
      // Success means the published data is on disk, as for extraction. A
      // failure there stops it, whatever its items went on past.
      if (flush && (!state.published.note(stage.fd) || !state.published.flush())) {
        const int error = errno;
        zpf::forget_went_on();
        return guarded.result(state.unwritable(made.shown.empty() ? made.walk : made.shown, error));
      }
      removeStage(stage, state);
      for (const auto &pass : passes)
        removeStage(*pass, state);
      if (!staging && !state.failures.empty())
        return guarded.result(zpf::went_on(state.failures.front().result));
      return guarded.result(staging);
    };
    int64_t result = selection.pointers.empty() ? ZPFM_OK : run(false);
    if (!stored.empty() && !ended) {
      selection.pointers = std::move(stored);
      const int64_t second = run(true);
      result = ended || !result ? second : result;
    }
    if (keep && result == ZPFM_OK)
      keepAnswer(pw, *id);
    return result;
  } catch (int64_t r) {
    return guarded.result(r);
  } catch (const std::bad_alloc &) {
    return guarded.result(ZPFM_ERR_NO_MEM);
  } catch (const fs::filesystem_error &e) {
    return guarded.result(zpf::system_result(e.code(), ZPFM_ERR_WRITE));
  } catch (...) {
    return guarded.result(zpf::abi_exception());
  }
}
} // namespace zpf_parts
extern "C" int64_t zpf_operation_read_extract(const ZpfOperationIdentity *id, const char *const *items,
                                              int64_t count, const char *destination,
                                              const ZpfExtractOptions *options,
                                              const ZpfmUpdateCallbacks *callbacks) {
  const zpf::OperationEnd end(callbacks);
  return end(zpf::entry(
      [&]() -> int64_t { return readExtract(id, items, count, destination, options, callbacks); }));
}
extern "C" int64_t zpf_operation_read_extract_into(const ZpfOperationIdentity *id, const char *const *items,
                                                   int64_t count, const char *destination, const char *leaf,
                                                   const ZpfExtractOptions *options,
                                                   const ZpfmUpdateCallbacks *callbacks) {
  const zpf::OperationEnd end(callbacks);
  return end(zpf::entry([&]() -> int64_t {
    return readExtract(id, items, count, destination, options, callbacks, {}, true, true, leaf);
  }));
}
extern "C" int64_t zpf_operation_read_extract_scratch(const ZpfOperationIdentity *id,
                                                      const char *const *items, int64_t count,
                                                      const char *destination,
                                                      const ZpfExtractOptions *options,
                                                      const ZpfmUpdateCallbacks *callbacks) {
  const zpf::OperationEnd end(callbacks);
  return end(zpf::entry([&]() -> int64_t {
    return readExtract(id, items, count, destination, options, callbacks, {}, false, false, nullptr, true,
                       true);
  }));
}
extern "C" int64_t zpf_operation_read_verify(const ZpfOperationIdentity *id, const char *const *items,
                                             int64_t count, const char *method,
                                             const ZpfmReadCallbacks *callbacks, void *user,
                                             void (*report)(void *, const char *)) {
  return zpf_operation_read_verify_text(id, items, count, method, callbacks, user, report, nullptr, nullptr);
}
extern "C" int64_t zpf_operation_read_verify_text(const ZpfOperationIdentity *id, const char *const *items,
                                                  int64_t count, const char *method,
                                                  const ZpfmReadCallbacks *callbacks, void *user,
                                                  void (*report)(void *, const char *), ZpfTextLookup lookup,
                                                  void *textUser) {
  if (callbacks && callbacks->struct_size != sizeof(*callbacks))
    return ZPFM_ERR_INVALID_ARG;
  const ZpfmUpdateCallbacks update{
      sizeof(update),
      callbacks ? *callbacks : ZpfmReadCallbacks{sizeof(ZpfmReadCallbacks), nullptr, nullptr, nullptr},
      nullptr};
  return zpf_operation_read_verify_progress_text(id, items, count, method, &update, user, report, lookup,
                                                 textUser, nullptr, nullptr);
}
extern "C" int64_t zpf_operation_read_verify_progress_text(
    const ZpfOperationIdentity *id, const char *const *items, int64_t count, const char *method,
    const ZpfmUpdateCallbacks *callbacks, void *user, ZpfmReportFn report, ZpfTextLookup lookup,
    void *textUser, void *progressUser, ZpfArchiveProgressFn progressObserver) {
  const zpf::OperationEnd end(callbacks);
  return end(zpf::entry([&]() -> int64_t {
    if (!method || !*method || !report)
      return ZPFM_ERR_INVALID_ARG;
    ZpfmUpdateCallbacks original{
        sizeof(original), ZpfmReadCallbacks{sizeof(ZpfmReadCallbacks), nullptr, nullptr, nullptr}, nullptr};
    if (callbacks)
      original = *callbacks;
    if (!readArgs(id, items, count, &original))
      return ZPFM_ERR_INVALID_ARG;
    std::lock_guard<std::recursive_mutex> lock(archiveMutationMutex);
    RetainedRead guarded{*id, &original};
    try {
      readCheck(guarded.result(ZPFM_OK));
      auto guardcb = guarded.callbacks();
      ExtractPassword pw{&guardcb, "", false};
      offerKept(pw, *id);
      auto cb = readPasswordCallbacks(pw);
      ReadSelection selection;
      selection.select(*id, items, count, pw, cb);
      std::vector<std::string> reports;
      auto collect = [](void *p, const char *text) {
        static_cast<std::vector<std::string> *>(p)->emplace_back(text);
      };
      int64_t result = ZPFM_OK;
      if (!selection.pointers.empty()) {
        if (std::string(method) == "Test") {
          // The test goes on past failing items, as upstream's does. Only the
          // final attempt's failures are reported: a remembered password that
          // fails is asked about, and declining keeps the attempt's result.
          std::vector<Failure> failures;
          for (;;) {
            reports.clear();
            failures.clear();
            pw.begin();
            auto items = readItemCallbacks(pw);
            auto r = verify(id->source.path.c_str(), selection.pointers.data(), selection.pointers.size(),
                            "Test", &items.read, &reports, collect, nullptr, false, false, {lookup, textUser},
                            id->flat, id, progressUser, progressObserver, &items, &failures);
            readCheck(guarded.result(ZPFM_OK));
            if (!r)
              break;
            if (pw.retryItems(encryptedFailure(failures), r))
              continue;
            if (pw.stopped)
              throw pw.stopped;
            for (const auto &failure : failures)
              guardcb.event(guardcb.read.user, failure.kind, failure.path.c_str(), failure.result);
            throw r;
          }
        } else {
          // A hash reads the members as streams and goes on past a damaged one,
          // which is reported and left out. A remembered password that fails is
          // asked about, and the answer starts it over.
          std::vector<Failure> failures;
          for (;;) {
            reports.clear();
            failures.clear();
            pw.begin();
            auto items = readItemCallbacks(pw);
            result = verify(id->source.path.c_str(), selection.pointers.data(), selection.pointers.size(),
                            method, &items.read, &reports, collect, nullptr, false, false, {lookup, textUser},
                            id->flat, id, progressUser, progressObserver, &items, &failures);
            readCheck(guarded.result(ZPFM_OK));
            if (result < ZPFM_OK)
              throw result;
            if (failures.empty() || !pw.retryItems(encryptedFailure(failures), failures.front().result))
              break;
          }
          if (pw.stopped)
            throw pw.stopped;
          for (const auto &failure : failures)
            guardcb.event(guardcb.read.user, failure.kind, zpf::archive_text(failure.path).c_str(),
                          failure.result);
        }
      }
      readCheck(guarded.result(ZPFM_OK));
      for (const auto &line : reports) {
        // A report line names an archive's item: at most kArchiveTextMax bytes.
        report(user, zpf::archive_text(line).c_str());
        readCheck(guarded.result(ZPFM_OK));
      }
      return result;
    } catch (int64_t r) {
      return guarded.result(r);
    } catch (const std::bad_alloc &) {
      return guarded.result(ZPFM_ERR_NO_MEM);
    } catch (const fs::filesystem_error &e) {
      return guarded.result(zpf::system_result(e.code(), ZPFM_ERR_DATA));
    } catch (...) {
      return guarded.result(zpf::abi_exception());
    }
  }));
}
// zpf_operation_read_enter; with into, the level's view at directory (Flat
// View when flat) is the open that checks the member, made in into and given
// to *shown, so the member is opened, and its password asked, once.
static int64_t readEnter(const ZpfOperationIdentity *id, const char *member, const char *format,
                         const ZpfmReadCallbacks *callbacks, ZpfmCtx *into, const char *directory, bool flat,
                         ZpfmFolder **shown, ZpfOperationIdentity **out) {
  if (out)
    *out = nullptr;
  if (shown)
    *shown = nullptr;
  if (!id || !member || !*member || !format || !out || (into && (!shown || !directory)) ||
      (callbacks && callbacks->struct_size != sizeof(*callbacks)))
    return ZPFM_ERR_INVALID_ARG;
  std::lock_guard<std::recursive_mutex> lock(archiveMutationMutex);
  // Flat View and Tree view name a row by its path below the level's folder:
  // a member named so is looked up, copied out and kept as Flat View's,
  // whichever of the two shows it.
  ZpfOperationIdentity rows;
  try {
    readCheck(zpf_operation_identity_check(id));
    if (!id->flat && std::strchr(member, '/')) {
      rows = *id;
      rows.flat = true;
      id = &rows;
    }
    ZpfmUpdateCallbacks original{
        sizeof(original),
        callbacks ? *callbacks : ZpfmReadCallbacks{sizeof(ZpfmReadCallbacks), nullptr, nullptr, nullptr},
        nullptr};
    RetainedRead guarded{*id, &original};
    auto guardcb = guarded.callbacks();
    ExtractPassword pw{&guardcb, "", false};
    auto cb = readPasswordCallbacks(pw);
    std::vector<std::string> parts;
    if (!zpf::archiveParts(member, parts) || (parts.size() == 1 && parts[0].empty()))
      return ZPFM_ERR_INVALID_ARG;
    // First validate an exact non-directory selection. Resolve Flat member paths
    // against the same parent view, never against a host path.
    Context ctx;
    readCheck(zpfm_open(nullptr, &ctx.p));
    ZpfmFolder *folder = nullptr;
    if (const int64_t opened = zpf_operation_identity_reopen(id, ctx.p, &cb.read, &folder))
      readCheck(guarded.result(pw.openResult(opened)));
    readCheck(guarded.result(ZPFM_OK));
    int64_t n = 0;
    readCheck(zpfm_folder_get_num_items(folder, &n));
    bool found = false;
    std::vector<std::string> siblings;
    const auto parent = fs::path(member).parent_path();
    std::string text;
    for (int64_t i = 0; i < n; ++i) {
      ZpfmProp p{};
      readCheck(zpf_item_prop(folder, i, ZPFM_ITEM_PROP_NAME, &p, text));
      if (p.kind != ZPFM_KIND_STR)
        return ZPFM_ERR_DATA;
      std::string name = p.v.str;
      readCheck(zpfm_folder_get_item_prop(folder, i, ZPFM_ITEM_PROP_IS_FOLDER, &p, nullptr, 0));
      bool dir = p.kind == ZPFM_KIND_BOOL && p.v.i64;
      if (name == member) {
        // Of two items of one name either could be meant (operations name
        // items, not rows).
        if (found)
          return ZPFM_ERR_DUPLICATE_NAME;
        if (dir)
          return ZPFM_ERR_NOT_SUPPORTED;
        found = true;
      }
      const fs::path candidate(name);
      if (!dir && candidate.parent_path() == parent &&
          (name == member || volumePart(fs::path(member).filename().string(), candidate.filename().string())))
        siblings.push_back(name);
    }
    if (!found)
      return ZPFM_ERR_NOT_FOUND;
    // Whether the parent, open here, takes the level's copy back: menus ask
    // the level later without opening the parent again.
    // A parent whose state cannot be read closes the level for changes, not
    // for reading; out of memory ends the operation.
    int64_t parentCaps = 0, parentReason = 0;
    const int64_t parentState = zpf_archive_write_state(folder, &parentCaps, &parentReason);
    if (parentState == ZPFM_ERR_NO_MEM)
      readCheck(parentState);
    const bool parentWritable =
        parentState == ZPFM_OK && (parentCaps & ZPF_OPERATION_MUTATION_WRITEBACK) != 0;
    std::vector<const char *> ptrs;
    for (auto &name : siblings)
      ptrs.push_back(name.c_str());
    auto cache = std::make_shared<NestedLevel>();
    ZpfExtractOptions opts{
        ZPF_EXTRACT_OPTIONS_VERSION, sizeof(opts), 0, 1, 0, nullptr, nullptr, nullptr, nullptr};
    if (pw.used)
      pw.available = true;
    // Nothing lists the member's items here: an encrypted one that failed
    // answers as a wrong password, as an open's.
    readCheck(pw.itemsResult(
        readExtract(id, ptrs.data(), ptrs.size(), cache->stage.path.c_str(), &opts, &cb, {}, false)));
    // The member was opened as an item: a password asked for it is kept for
    // the parent level, as upstream's OpenItemInArchive keeps it.
    keepAnswer(pw, *id);
    // The member is where upstream wrote it in the stage.
    const auto written = zpf::archiveWrittenPath(parts, true);
    zpf::published_name(written);
    const auto path = cache->stage.path / written;
    // Do not follow an archive-created link when opening a nested source.
    fs::path current = cache->stage.path;
    for (const auto &part : fs::path(written)) {
      current /= part;
      if (zpf::os::is_symlink(zpf::os::symlink_status(current)))
        return current == path ? ZPFM_ERR_NOT_REGULAR : ZPFM_ERR_FOLDER_LINK;
    }
    if (!zpf::os::is_regular_file(zpf::os::symlink_status(path)))
      return ZPFM_ERR_NOT_REGULAR;
    ZpfmCtx *const where = into ? into : ctx.p;
    const auto at = into && *directory ? path.string() + "/" + directory : path.string();
    ZpfmFolder *nested = nullptr;
    // A view made for the caller is the caller's to close, until it is given.
    struct Shown {
      ZpfmCtx *ctx;
      ZpfmFolder *&folder;
      ~Shown() {
        if (ctx && folder)
          zpfm_folder_close(ctx, folder);
      }
    } owned{into, nested};
    // The child is a new archive open. A password used successfully for its
    // parent must not make a non-archive child's NO_FORMAT a wrong password, or
    // supply the parent's secret as the child's initial password.
    pw.used = false;
    pw.available = false;
    pw.answered = false;
    pw.declinedHere = false;
    pw.initial.clear();
    const int64_t r = *format ? zpf_open_format(where, at.c_str(), format, &cb.read, &nested)
                              : zpfm_folder_open_with_callbacks(where, at.c_str(), &cb.read, &nested);
    if (const int64_t now = id->check())
      return now;
    if (r)
      throw pw.openResult(r);
    if (into && flat)
      readCheck(zpf_folder_flat_in_place(nested));
    ZpfOperationIdentity *captured = nullptr;
    readCheck(zpf_operation_identity_capture(nested, &captured));
    std::unique_ptr<ZpfOperationIdentity> result(captured);
    result->parent = std::make_shared<ZpfOperationIdentity>(*id);
    result->cache = cache;
    result->member = member;
    result->parentWritable = parentWritable;
    result->flat = into && flat;
    readCheck(zpf_operation_identity_check(result.get()));
    if (into) {
      // As zpf_operation_identity_reopen keeps a level's view.
      nested->OpenIdentity = std::make_shared<ZpfOperationIdentity>(*result);
      nested->Inspection = true; // private read cache is not a mutation destination
      *shown = nested;
      nested = nullptr;
    }
    *out = result.release();
    return ZPFM_OK;
  } catch (int64_t r) {
    const int64_t now = id->check();
    return now ? now : r;
  } catch (const std::bad_alloc &) {
    return ZPFM_ERR_NO_MEM;
  } catch (const fs::filesystem_error &e) {
    return zpf::system_result(e.code(), ZPFM_ERR_WRITE);
  } catch (...) {
    return zpf::abi_exception();
  }
}

extern "C" int64_t zpf_operation_read_enter(const ZpfOperationIdentity *id, const char *member,
                                            const char *format, const ZpfmReadCallbacks *callbacks,
                                            ZpfOperationIdentity **out) {
  return zpf::entry([&]() -> int64_t {
    return readEnter(id, member, format, callbacks, nullptr, nullptr, false, nullptr, out);
  });
}

int64_t zpf_operation_read_enter_view(const ZpfOperationIdentity *id, const char *member, const char *format,
                                      const ZpfmReadCallbacks *callbacks, ZpfmCtx *into,
                                      const char *directory, int64_t flat, ZpfmFolder **shown,
                                      ZpfOperationIdentity **out) {
  if (!into || (flat != 0 && flat != 1)) {
    if (out)
      *out = nullptr;
    if (shown)
      *shown = nullptr;
    return ZPFM_ERR_INVALID_ARG;
  }
  ZpfCtxUse use(into);
  return readEnter(id, member, format, callbacks, into, directory, flat != 0, shown, out);
}
