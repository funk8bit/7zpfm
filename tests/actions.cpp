// 7zpfm's action checks. Each calls the core's C functions as the clients do,
// in a new folder of its own, then compares the files with what went in. Inputs
// are made here or by Python; Python, and stock 7-Zip where it is installed,
// also read what 7zpfm wrote, so that a mistake made both ways shows.
// tests/run starts it: actions <new folder> <python> <sample.rar> [<stock 7-Zip>]
// It prints one line per check, and under a failure what differed.
#include "archive/zpfm_archive.h"
#include "archive/zpfm_compress.h"
#include "archive/zpfm_compress_advanced.h"
#include "archive/zpfm_memory.h"
#include "archive/zpfm_open.h"
#include "archive/zpfm_operation_identity.h"
#include "archive/zpfm_operation_mutation.h"
#include "archive/zpfm_operation_read.h"
#include "archive/zpfm_password_retry.h"
#include "checksum/zpfm_checksum.h"
#include "commands/zpfm_command_gate.h"
#include "commands/zpfm_command_plan.h"
#include "display/zpfm_selection_type.h"
#include "display/zpfm_view.h"
#include "extract/zpfm_extract.h"
#include "extract/zpfm_extract_run.h"
#include "flat/zpfm_flat.h"
#include "launch/zpfm_cli.h"
#include "launch/zpfm_external.h"
#include "launch/zpfm_open_safety.h"
#include "link/zpfm_link.h"
#include "metadata/zpfm_metadata.h"
#include "mutate/zpfm_mutate_path.h"
#include "naming/zpfm_naming.h"
#include "navigation/zpfm_navigation.h"
#include "options/zpfm_options.h"
#include "parts/zpfm_file_parts.h"
#include "places/zpfm_places.h"
#include "replace/zpfm_replace.h"
#include "scratch/zpfm_scratch.h"
#include "text/zpfm_text.h"
#include "transfer/zpfm_transfer_run.h"
#include "transfer/zpfm_transfer_target.h"
#include "trash/zpfm_trash.h"
#include "tree/zpfm_tree.h"
#include "zpfm.h"
#include "zpfm_settings.h"
#ifndef __APPLE__
#include "linux/zpfm_linux_desktop.h"
#include "linux/zpfm_linux_dnd.h"
#include "linux/zpfm_linux_process.h"
#include <cerrno>
#include <poll.h>
#include <pwd.h>
#endif
#include <algorithm>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <random>
#include <string>
#include <stdexcept>
#include <sys/stat.h>
#include <sys/wait.h>
#include <tuple>
#include <unistd.h>
#include <vector>
#ifdef __APPLE__
#include <sys/xattr.h>
#endif
namespace fs = std::filesystem;
// Relative path -> a file's content, "<folder>", or "<link> " and its target (tree()).
using Tree = std::map<std::string, std::string>;

static fs::path work, sample;        // absolute: the core takes absolute paths
static std::string python, sevenzip; // sevenzip is empty when none is installed
static std::string events;           // what the core reported during the current check
static std::string answer;           // the answer to a password question; empty declines it
static int items = 0, stop_at = 0;   // items begun, and the one that cancels
static std::string stopped, last;    // the item the cancel came at; the last row printed
static int failures = 0, files_at_start = 0;
static std::string descriptors, temporary; // the first check after which a file stayed open, an item was left
static const char *kItems[] = {"a.txt", "sub"}; // input()'s items

// Python's reading of a zip, a tar or one compressed file into a folder.
static const char *kUnpack = "import bz2,gzip,lzma,os,sys,tarfile,zipfile\n"
                             "a,d=sys.argv[1:]\n"
                             "x=a.rsplit('.',1)[1]\n"
                             "if x=='zip': zipfile.ZipFile(a).extractall(d)\n"
                             "elif x=='tar': tarfile.open(a).extractall(d,filter='data')\n"
                             "else:\n"
                             " os.makedirs(d)\n"
                             " with {'gz':gzip,'bz2':bz2,'xz':lzma}[x].open(a) as i:\n"
                             "  open(os.path.join(d,os.path.basename(a)[:-len(x)-1]),'wb').write(i.read())\n";
// Python's making of a zip (stored) or a tar of a folder's items.
static const char *kPack = "import os,sys,tarfile,zipfile\n"
                           "s,a=sys.argv[1:]\n"
                           "if a.endswith('.tar'):\n"
                           " with tarfile.open(a,'w') as t:\n"
                           "  for n in sorted(os.listdir(s)): t.add(os.path.join(s,n),n)\n"
                           "else:\n"
                           " with zipfile.ZipFile(a,'w') as z:\n"
                           "  for r,_,names in os.walk(s):\n"
                           "   for n in sorted(names): p=os.path.join(r,n); z.write(p,os.path.relpath(p,s))\n";
// Python's check of a checksum file in folder d: every file there but it has a line, with hashlib's SHA-256.
static const char *kSums = "import hashlib,os,sys\n"
                           "f,d=sys.argv[1:]\n"
                           "lines=open(f,encoding='utf-8-sig').read().splitlines()\n"
                           "for l in lines:\n"
                           " h,n=l.split(' ',1); n=n.lstrip(' *')\n"
                           " if hashlib.sha256(open(os.path.join(d,n),'rb').read()).hexdigest()!=h.lower(): sys.exit(l)\n"
                           "sys.exit(len(lines)!=sum(len(f) for _,_,f in os.walk(d))-1)\n";
// Python's reading of a.txt's comment in a zip.
static const char *kComment = "import sys,zipfile\n"
                              "a,c=sys.argv[1:]\n"
                              "sys.exit(zipfile.ZipFile(a).getinfo('a.txt').comment!=c.encode())\n";
// Python's making, in folder d, of a tar and a zip whose items lead out of where they are extracted: "../",
// an absolute path and a link into folder o, and a file through the link; and a setuid file.
static const char *kEvil = "import io,sys,tarfile,zipfile\n"
                           "d,o=sys.argv[1:]\n"
                           "def add(t,name,data=b'x',**kw):\n"
                           " i=tarfile.TarInfo(name); i.size=len(data); [setattr(i,k,v) for k,v in kw.items()]\n"
                           " t.addfile(i,io.BytesIO(data))\n"
                           "with tarfile.open(d+'/evil.tar','w') as t:\n"
                           " add(t,'../up'); add(t,o+'/absolute'); add(t,'suid',mode=0o4755)\n"
                           " add(t,'link',b'',type=tarfile.SYMTYPE,linkname=o); add(t,'link/through')\n"
                           "zipfile.ZipFile(d+'/evil.zip','w').writestr('../zipup','x')\n";
// Python's making ("make") or checking of folders 100 deep in d, a file at the bottom, through descriptors: the
// path is longer than the system takes in one call.
static const char *kDeep = "import os,sys\n"
                           "d,mode=sys.argv[1:]\n"
                           "fd=os.open(d,os.O_RDONLY)\n"
                           "for i in range(100):\n"
                           " n='%03d'%i+'-'*50\n"
                           " if mode=='make': os.mkdir(n,dir_fd=fd)\n"
                           " fd=os.open(n,os.O_RDONLY,dir_fd=fd)\n"
                           "if mode=='make': os.write(os.open('deep.txt',os.O_WRONLY|os.O_CREAT,0o644,dir_fd=fd),b'deep')\n"
                           "else: sys.exit(os.read(os.open('deep.txt',os.O_RDONLY,dir_fd=fd),9)!=b'deep')\n";

static std::string read(const fs::path &p) {
  std::ifstream in(p, std::ios::binary);
  return {std::istreambuf_iterator<char>(in), {}};
}
// With modes, each file and folder starts with its permission bits.
static Tree tree(const fs::path &root, bool modes = false) {
  Tree out;
  if (fs::is_directory(root))
    for (auto &e : fs::recursive_directory_iterator(root)) {
      std::string &v = out[e.path().lexically_relative(root).string()];
      if (e.is_symlink()) {
        v = "<link> " + fs::read_symlink(e.path()).string();
        continue;
      }
      char mode[16] = "";
      if (modes)
        snprintf(mode, sizeof mode, "%o ", unsigned(e.status().permissions() & fs::perms::mask));
      v = mode + (e.is_directory() ? std::string("<folder>") : read(e.path()));
    }
  return out;
}
// Empty when the trees are the same; else each name that is missing, changed or extra.
static std::string differ(const Tree &want, const Tree &got) {
  std::string d;
  for (auto &[name, data] : want)
    d += !got.count(name) ? " missing " + name : got.at(name) != data ? " changed " + name : "";
  for (auto &[name, data] : got)
    d += want.count(name) ? "" : " extra " + name;
  return d;
}
// Whether a file in got holds what it held in want.
static bool gave(const Tree &want, const Tree &got) {
  for (auto &[name, data] : got)
    if (data != "<folder>" && want.count(name) && want.at(name) == data)
      return true;
  return false;
}
static void put(const fs::path &p, const std::string &s) {
  fs::create_directories(p.parent_path());
  std::ofstream(p, std::ios::binary) << s;
}
// What most checks start from: a file, and a folder with a larger file and an accented name.
static Tree input(const fs::path &dir) {
  put(dir / "a.txt", "hello");
  put(dir / "sub/b.bin", std::string(300000, 'x'));
  put(dir / "sub/\xC3\xA9t\xC3\xA9.txt", "accent");
  return tree(dir);
}
// n bytes that do not compress, the same in every run.
static std::string noise(size_t n) {
  std::mt19937 random(7);
  std::string s(n, 0);
  for (char &c : s)
    c = char(random());
  return s;
}
static uint32_t crc32(const std::string &s) {
  uint32_t c = ~0u;
  for (unsigned char b : s) {
    c ^= b;
    for (int i = 0; i < 8; i++)
      c = c >> 1 ^ (0xEDB88320u & (0u - (c & 1)));
  }
  return ~c;
}

static int open_files() {
  return int(std::distance(fs::directory_iterator("/dev/fd"), fs::directory_iterator()));
}
// The core's temporary items left behind: anything in TMPDIR but the empty work folder it keeps until the
// process ends, and anything named ".zpf-..." beside what an operation wrote.
static std::string leftovers() {
  std::string found;
  std::error_code ec;
  fs::recursive_directory_iterator i(work, fs::directory_options::skip_permission_denied, ec), end;
  for (; !ec && i != end; i.increment(ec)) {
    const fs::path rel = i->path().lexically_relative(work);
    const std::string name = i->path().filename().string();
    if ((*rel.begin() == "tmp" && rel != "tmp" && !(name.rfind("zpf-update-", 0) == 0 && fs::is_empty(i->path()))) ||
        name.rfind(".zpf-", 0) == 0)
      found += " " + rel.string();
  }
  return found;
}
// After each check, once it has let go of what it held: the first after which a file stayed open or a temporary
// item was left.
static void watch() {
  if (int n = open_files(); descriptors.empty() && n != files_at_start)
    descriptors = std::to_string(n) + " open after " + last + ", " + std::to_string(files_at_start) + " at the start";
  if (temporary.empty())
    if (std::string l = leftovers(); !l.empty())
      temporary = "after " + last + ":" + l;
}
static void line(const char *status, const char *id, const std::string &what, const std::string &problem) {
  printf("%s  %-22s %s\n", status, id, what.c_str());
  if (!problem.empty())
    printf("      %s\n", problem.c_str());
  last = std::string(id) + " " + what;
}
static void row(const char *id, const std::string &what, const std::string &problem) {
  line(problem.empty() ? "ok  " : "FAIL", id, what, problem);
  failures += !problem.empty();
}
static void skip(const char *id, const std::string &what, const std::string &why) {
  line("skip", id, what + ": " + why, "");
}

static int64_t note(void *, int64_t kind, const char *path, int64_t result) {
  if (kind == ZPFM_UPDATE_ITEM && ++items == stop_at)
    return stopped = path, 1; // a cancel part way
  if (kind == ZPFM_UPDATE_ERROR || kind == ZPFM_UPDATE_MESSAGE || kind == ZPFM_UPDATE_INPUT_SKIPPED ||
      kind == ZPFM_UPDATE_ITEM_ERROR || kind == ZPFM_UPDATE_ENCRYPTED_ERROR)
    events += std::string(" [") + (path ? path : "") + ": " + zpfm_strerror(result) + "]";
  return 0;
}
static int64_t give(void *, const char **password) {
  *password = answer.c_str();
  return answer.empty() ? ZPF_PASSWORD_DECLINED : ZPFM_OK;
}
static void ignore(void *, const char *) {}
static ZpfmUpdateCallbacks callbacks() {
  events.clear();
  answer.clear();
  items = stop_at = 0;
  ZpfmUpdateCallbacks cb{};
  cb.struct_size = sizeof cb;
  cb.read.struct_size = sizeof cb.read;
  cb.read.password = give;
  cb.event = note;
  return cb;
}
// A failed call: its result, and what the core reported on the way.
static std::string said(const std::string &call, int64_t r) {
  return call + " returned " + std::to_string(r) + " (" + zpfm_strerror(r) + ")" + events;
}
static std::string q(const std::string &s) {
  std::string o = "'";
  for (char c : s)
    o += c == '\'' ? std::string("'\\''") : std::string(1, c);
  return o + "'";
}
// Runs Python or stock 7-Zip, its output discarded and its errors shown; empty when it succeeds.
static std::string helper(const std::string &command, const std::string &failure) {
  int s = std::system((command + " >/dev/null").c_str());
  if (!WIFEXITED(s))
    return failure + " (status " + std::to_string(s) + ")";
  return WEXITSTATUS(s) ? failure + " (exit " + std::to_string(WEXITSTATUS(s)) + ")" : "";
}
static std::string py(const char *script, const fs::path &a, const fs::path &b) {
  return helper(q(python) + " -I -c " + q(script) + " " + q(a.string()) + " " + q(b.string()),
                "Python failed on " + a.string());
}
static std::string pack(const fs::path &in, const fs::path &a) { return py(kPack, in, a); }
static std::string seven(const fs::path &in, const fs::path &a) {
  return helper(q(sevenzip) + " a -bd " + q(a.string()) + " " + q(in.string()) + "/*",
                "stock 7-Zip could not make " + a.string());
}
static ZpfArchiveOptions archiving(const char *format) {
  ZpfArchiveOptions o{};
  o.struct_size = sizeof o;
  o.abi_version = zpf_archive_abi_version();
  o.format = format;
  return o;
}
static ZpfExtractOptions extracting(int64_t overwrite) {
  ZpfExtractOptions e{};
  e.abi_version = ZPF_EXTRACT_OPTIONS_VERSION;
  e.struct_size = sizeof e;
  e.overwrite_mode = overwrite;
  return e;
}
// Add of input()'s items, and Extract of one archive on disk; empty when it succeeds.
static std::string create(const fs::path &in, const fs::path &a, const ZpfArchiveOptions &o,
                          const ZpfmUpdateCallbacks &cb) {
  int64_t r = zpf_archive_run(in.c_str(), a.c_str(), kItems, 2, &o, &cb);
  return r ? said("zpf_archive_run", r) : "";
}
static std::string extract(const fs::path &a, const fs::path &x, const ZpfExtractOptions &e,
                           const ZpfmUpdateCallbacks &cb) {
  const char *list[] = {a.c_str()};
  int64_t r = zpf_extract_batch(list, 1, x.c_str(), nullptr, &e, &cb);
  return r ? said("extracting " + a.filename().string(), r) : "";
}
// A copy or move of names in folder, or in source's view, into the folder to, as the Copy and Move dialog runs
// it: the folder made, then the run.
static int64_t transfer(const ZpfOperationIdentity *source, const char *folder, const char *const *names,
                        int64_t count, const fs::path &to, int64_t flags, const ZpfmUpdateCallbacks &cb) {
  const ZpfTransferRun run{sizeof run, source, folder, names, count, nullptr, to.c_str(), ZPF_TARGET_FOLDER, flags};
  int64_t r = zpf_transfer_target_make(ZPF_TARGET_FOLDER, to.c_str());
  return r ? r : zpf_transfer_run(&run, &cb, nullptr, nullptr);
}
// Reads an archive into x with another reader than 7zpfm: Python for zip, tar and one compressed file, stock
// 7-Zip for the rest, and 7zpfm only when there is no stock 7-Zip.
static std::string unpack(const fs::path &a, const fs::path &x) {
  if (a.extension() != ".7z" && a.extension() != ".wim")
    return py(kUnpack, a, x);
  if (sevenzip.empty())
    return extract(a, x, extracting(1), callbacks());
  return helper(q(sevenzip) + " x -y -bd " + q("-o" + x.string()) + " " + q(a.string()),
                "stock 7-Zip could not read " + a.string());
}
// An archive's view as a panel holds it: the archive open in a context, and its identity.
struct View {
  ZpfmCtx *ctx{};
  ZpfmFolder *folder{};
  ZpfOperationIdentity *id{};
  ~View() { close(); }
  void close() {
    if (id)
      zpf_operation_identity_free(id);
    zpfm_close(ctx);
    ctx = nullptr, folder = nullptr, id = nullptr;
  }
  std::string open(const fs::path &path, const ZpfmReadCallbacks *read = nullptr) {
    close();
    if (int64_t r = zpfm_open(nullptr, &ctx))
      return said("zpfm_open", r);
    if (int64_t r = zpfm_folder_open_with_callbacks(ctx, path.c_str(), read, &folder))
      return said("opening " + path.string(), r);
    if (int64_t r = zpf_operation_identity_capture(folder, &id))
      return said("zpf_operation_identity_capture", r);
    return "";
  }
};
// A folder's items in the order a panel shows them: each name, then its size, or "/" for a folder.
static std::string listing(ZpfmFolder *f, bool folders = true) {
  std::string out;
  int64_t n = 0, i = 0;
  zpfm_folder_get_num_items(f, &n);
  for (int64_t pos = 0; pos < n && !zpfm_folder_get_order(f, pos, &i); pos++) {
    char text[1024];
    ZpfmProp name{}, size{}, folder{};
    zpfm_folder_get_item_prop(f, i, ZPFM_ITEM_PROP_NAME, &name, text, sizeof text);
    zpfm_folder_get_item_prop(f, i, ZPFM_ITEM_PROP_SIZE, &size, nullptr, 0);
    zpfm_folder_get_item_prop(f, i, ZPFM_ITEM_PROP_IS_FOLDER, &folder, nullptr, 0);
    if (!folders && folder.v.i64 == ZPFM_TRUE)
      continue;
    out += (out.empty() ? "" : ", ") + std::string(name.kind == ZPFM_KIND_STR ? name.v.str : "?") +
           (folder.v.i64 == ZPFM_TRUE ? "/" : " " + std::to_string(size.v.i64));
  }
  return out;
}

// ZPF.START.SETTINGS_CORRUPT: start as a client starts, from a damaged settings file: the warning names it, and
// it stays as it was. The core reads ZPF_KV_FILE once, so a child process does it, forked before anything here
// reads settings or starts a thread.
static void settings_corrupt() {
  fs::path file = work / "settings/7zpfm.conf";
  const std::string damaged = "FM/ShowDots=1\nthis line is not a setting\n\xFF\xFE\n";
  put(file, damaged);
  fflush(stdout);
  pid_t pid = fork();
  if (pid == 0) {
    setenv("ZPF_KV_FILE", file.c_str(), 1);
    char text[8192] = "";
    ZpfmSetting value{};
    zpf_settings_store_warning_text(nullptr, nullptr, text, sizeof text);
    zpfm_settings_get("FM/ShowDots", ZPFM_SETTING_BOOL, &value, nullptr, 0);
    _exit(std::string(text).find(file.string()) == std::string::npos);
  }
  int status = 0;
  waitpid(pid, &status, 0);
  row("ZPF.START.SETTINGS_CORRUPT", "start from a damaged settings file",
      !WIFEXITED(status)        ? "the child ended by signal " + std::to_string(WTERMSIG(status))
      : WEXITSTATUS(status)     ? "the startup warning did not name the damaged file"
      : read(file) != damaged   ? "the damaged file was written over"
                                : "");
}

// ZPF.SAFETY.HOSTILE_ARCHIVE: open and test 200 copies of small archives, each cut short or with bytes changed,
// from a fixed seed. A child process does it, forked before anything here starts a thread, so that a crash or a
// hang ends only the child; "current" names the copy it was at.
static void hostile() {
  fs::path dir = work / "hostile";
  put(dir / "in/a.txt", "hello");
  put(dir / "in/sub/b.bin", noise(5000));
  fflush(stdout);
  pid_t pid = fork();
  if (pid == 0) {
    alarm(120);
    ZpfmUpdateCallbacks cb = callbacks();
    std::vector<std::pair<std::string, std::string>> bases = {{".rar", read(sample)}};
    for (const char *f : {"7z", "zip", "tar", "wim"}) {
      fs::path a = dir / (std::string("base.") + f);
      if (!create(dir / "in", a, archiving(f), cb).empty())
        _exit(2);
      bases.push_back({a.extension().string(), read(a)});
    }
    std::mt19937 rng(2026);
    for (int i = 0; i < 200; i++) {
      auto [extension, data] = bases[i % bases.size()];
      if (rng() % 2)
        data.resize(rng() % data.size());
      else
        for (int k = 1 + rng() % 8; k-- > 0;)
          data[rng() % data.size()] = char(rng());
      fs::path copy = dir / ("copy" + std::to_string(i) + extension);
      put(copy, data);
      put(dir / "current", copy.string());
      View v;
      if (v.open(copy, &cb.read).empty())
        zpf_operation_read_verify(v.id, nullptr, 0, "Test", &cb.read, nullptr, ignore);
    }
    _exit(0);
  }
  int status = 0;
  waitpid(pid, &status, 0);
  const std::string at = " at " + read(dir / "current");
  row("ZPF.SAFETY.HOSTILE_ARCHIVE", "open and test 200 damaged archives",
      WIFSIGNALED(status) && WTERMSIG(status) == SIGALRM ? "it hung" + at
      : WIFSIGNALED(status) ? "it crashed, signal " + std::to_string(WTERMSIG(status)) + at
      : WEXITSTATUS(status) ? "the child failed, exit " + std::to_string(WEXITSTATUS(status)) + at
                            : "");
}

// FM.PANEL.NAVIGATE: open a 7z, a zip and a tar made by other tools and enter sub: names and sizes as they went in.
static void navigate(const std::string &format) {
  fs::path dir = work / ("navigate-" + format), in = dir / "in", a = dir / ("other." + format);
  input(in);
  const std::string what = "enter a folder in a " + format + " made by " + (format == "7z" ? "stock 7-Zip" : "Python");
  if (format == "7z" && sevenzip.empty())
    return skip("FM.PANEL.NAVIGATE", what, "no stock 7-Zip");
  View v;
  std::string problem = format == "7z" ? seven(in, a) : pack(in, a);
  if (problem.empty())
    problem = v.open(a / "sub");
  if (problem.empty() && listing(v.folder) != "b.bin 300000, \xC3\xA9t\xC3\xA9.txt 6")
    problem = "listed: " + listing(v.folder);
  row("FM.PANEL.NAVIGATE", what, problem);
}

// FM.PANEL.NAVIGATE: list a zip inside a zip. FM.DLG.NESTED_UPDATE: delete a.txt there while the panel holds the
// level, then write the level into the outer zip as leaving it does: Python finds the change in the outer zip.
static void nested() {
  fs::path dir = work / "nested", in = dir / "in", outer = dir / "outer.zip", x = dir / "x";
  Tree want = input(in);
  want.erase("a.txt");
  const char *gone[] = {"a.txt"};
  ZpfmUpdateCallbacks cb = callbacks();
  View v;
  ZpfOperationIdentity *level{}, *now{};
  ZpfmFolder *folder{};
  std::string listed;
  fs::create_directories(dir / "nest");
  std::string problem = [&]() -> std::string {
    if (std::string p = pack(in, dir / "nest/inner.zip"); !p.empty() || !(p = pack(dir / "nest", outer)).empty() ||
                                                         !(p = v.open(outer)).empty())
      return p;
    if (int64_t r = zpf_operation_read_enter(v.id, "inner.zip", "", &cb.read, &level))
      return said("zpf_operation_read_enter", r);
    if (int64_t r = zpf_operation_identity_reopen(level, v.ctx, &cb.read, &folder))
      return said("zpf_operation_identity_reopen", r);
    listed = listing(folder);
    if (int64_t r = zpf_operation_identity_hold(level))
      return said("zpf_operation_identity_hold", r);
    if (int64_t r = zpf_operation_mutation_delete(level, gone, 1, &cb))
      return said("zpf_operation_mutation_delete", r);
    if (int64_t r = zpf_operation_identity_current(level, &now))
      return said("zpf_operation_identity_current", r);
    if (int64_t r = zpf_operation_mutation_update_parent(now, &cb))
      return said("zpf_operation_mutation_update_parent", r);
    zpf_operation_identity_release(now, 0);
    if (std::string p = unpack(outer, x); !p.empty() || !(p = unpack(x / "inner.zip", x / "inner")).empty())
      return p;
    std::string d = differ(want, tree(x / "inner"));
    return d.empty() ? "" : "in the zip inside the outer zip:" + d;
  }();
  for (ZpfOperationIdentity *id : {level, now})
    if (id)
      zpf_operation_identity_free(id);
  row("FM.PANEL.NAVIGATE", "list a zip inside a zip",
      listed.empty() ? problem : listed == "sub/, a.txt 5" ? "" : "listed: " + listed);
  row("FM.DLG.NESTED_UPDATE", "change a zip inside a zip", problem);
}

// FM.VIEW.FLAT: Flat View of a zip three folders deep lists every file once, by its path.
static void flat() {
  fs::path dir = work / "flat", a = dir / "deep.zip";
  put(dir / "in/a.txt", "1");
  put(dir / "in/one/b.txt", "22");
  put(dir / "in/one/two/c.txt", "333");
  put(dir / "in/one/two/three/d.txt", "4444");
  ZpfmCtx *ctx{};
  ZpfmFolder *folder{};
  std::string problem = [&]() -> std::string {
    if (std::string p = pack(dir / "in", a); !p.empty())
      return p;
    if (int64_t r = zpfm_open(nullptr, &ctx))
      return said("zpfm_open", r);
    if (int64_t r = zpf_flat_open(ctx, a.c_str(), 1, nullptr, nullptr, &folder))
      return said("zpf_flat_open", r);
    std::string got = listing(folder, false);
    return got == "a.txt 1, one/b.txt 2, one/two/c.txt 3, one/two/three/d.txt 4" ? "" : "listed: " + got;
  }();
  zpfm_close(ctx);
  row("FM.VIEW.FLAT", "Flat View of a zip three folders deep", problem);
}

// FM.VIEW.SORT: sort a folder by name, then by size, largest first; its folder stays first.
static void sort() {
  fs::path dir = work / "sort";
  put(dir / "b.txt", "1");
  put(dir / "a.txt", "333");
  put(dir / "c.txt", "22");
  fs::create_directories(dir / "z");
  ZpfmCtx *ctx{};
  ZpfmFolder *folder{};
  std::string by_name, by_size;
  int64_t r = zpfm_open(nullptr, &ctx);
  if (!r)
    r = zpfm_folder_open(ctx, dir.c_str(), &folder);
  if (!r && !(r = zpfm_folder_resort(folder, ZPFM_SORT_ID_NAME, ZPFM_SORT_ASC, ZPFM_SORT_RAW_AUTO)))
    by_name = listing(folder);
  if (!r && !(r = zpfm_folder_resort(folder, ZPFM_SORT_ID_SIZE, ZPFM_SORT_DESC, ZPFM_SORT_RAW_AUTO)))
    by_size = listing(folder);
  zpfm_close(ctx);
  row("FM.VIEW.SORT", "sort by name",
      r ? said("sorting", r) : by_name == "z/, a.txt 3, b.txt 1, c.txt 2" ? "" : "by name: " + by_name);
  row("FM.VIEW.SORT", "sort by size, largest first",
      r ? said("sorting", r) : by_size == "z/, a.txt 3, c.txt 2, b.txt 1" ? "" : "by size: " + by_size);
}

// FM.ADD.RUN: create an archive of a folder's items, or for gzip, bzip2 and xz of one file, extract it, and
// compare; another reader extracts it too (unpack).
static void add_run(const std::string &format) {
  static const std::map<std::string, std::string> single = {{"gzip", "gz"}, {"bzip2", "bz2"}, {"xz", "xz"}};
  const bool one = single.count(format);
  fs::path dir = work / ("add-" + format), src = dir / (one ? "in/sub" : "in"), x = dir / "x";
  fs::path a = dir / (one ? "b.bin." + single.at(format) : "out." + format);
  Tree in = input(dir / "in");
  if (one)
    in = {{"b.bin", in["sub/b.bin"]}};
  std::string what = "create and extract " + format;
  const char *file[] = {"b.bin"};
  ZpfmUpdateCallbacks cb = callbacks();
  ZpfArchiveOptions o = archiving(format.c_str());
  std::string problem = [&]() -> std::string {
    if (int64_t r = zpf_archive_run(src.c_str(), a.c_str(), one ? file : kItems, one ? 1 : 2, &o, &cb))
      return said("zpf_archive_run", r);
    if (std::string p = extract(a, x, extracting(1), cb); !p.empty())
      return p;
    if (std::string d = differ(in, tree(x)); !d.empty())
      return "extracted by 7zpfm:" + d;
    if ((format == "7z" || format == "wim") && sevenzip.empty()) {
      what += " (no stock 7-Zip to read it too)";
      return "";
    }
    if (std::string p = unpack(a, dir / "other"); !p.empty())
      return p;
    std::string d = differ(in, tree(dir / "other"));
    return d.empty() ? "" : "extracted by the other reader:" + d;
  }();
  row("FM.ADD.RUN", what, problem);
}

// FM.ADD.ENCRYPT: a 7z with encrypted names and an AES zip, extracted with the right, a wrong and no password:
// only the right one gives the files, and the 7z shows no names without it. ZPF.PASSWORD.RETRY: a wrong
// password is not asked again.
static void encrypt(const std::string &format) {
  fs::path dir = work / ("encrypt-" + format), a = dir / ("secret." + format);
  const Tree in = input(dir / "in");
  const bool zip = format == "zip";
  ZpfArchiveProperty property{zip ? "em" : "he", ZPF_ARCHIVE_PROP_TEXT, 0, zip ? "AES256" : "on"};
  ZpfArchiveOptions o = archiving(format.c_str());
  o.password = "right";
  o.properties = &property;
  o.property_count = 1;
  if (std::string p = create(dir / "in", a, o, callbacks()); !p.empty())
    return row("FM.ADD.ENCRYPT", "create an encrypted " + format, p);
  struct {
    const char *id, *what, *given, *again;
  } tries[] = {{"FM.ADD.ENCRYPT", "the right password", "right", ""},
               {"FM.ADD.ENCRYPT", "a wrong password", "wrong", ""},
               {"FM.ADD.ENCRYPT", "no password", nullptr, ""},
               {"ZPF.PASSWORD.RETRY", "a wrong password, the right one not asked for", "wrong", "right"}};
  for (auto &t : tries) {
    fs::path x = dir / t.what;
    ZpfmUpdateCallbacks cb = callbacks();
    answer = t.again;
    ZpfExtractOptions e = extracting(1);
    e.password = t.given;
    std::string problem = extract(a, x, e, cb), d = differ(in, tree(x));
    if (std::string(t.given ? t.given : "") == "right")
      problem = !problem.empty() ? problem : d.empty() ? "" : "extracted:" + d;
    else // the files of the items that failed stay, as upstream keeps them, but none holds what went in
      problem = gave(in, tree(x)) ? "it gave files" : problem.empty() ? "it succeeded" : "";
    row(t.id, format + " with " + t.what, problem);
  }
  if (zip)
    return;
  View v;
  ZpfmUpdateCallbacks cb = callbacks();
  std::string p = v.open(a, &cb.read);
  row("FM.ADD.ENCRYPT", "7z with encrypted names: no names without the password",
      p.empty() ? "it opened, listing " + listing(v.folder) : "");
}

// FM.ADD.VOLUMES: split a 7z into volumes and extract from the first. ZPF.VOLSET.NO_UPDATE: a change to the
// volumes is refused with a reason (the probe's), and they stay as they were.
static void volumes() {
  fs::path dir = work / "volumes", in = dir / "in", first = dir / "split.7z.001", x = dir / "x";
  put(in / "a.txt", "hello");
  put(in / "sub/noise.bin", noise(300000));
  const Tree want = tree(in);
  ZpfmUpdateCallbacks cb = callbacks();
  ZpfArchiveOptions o = archiving("7z");
  int64_t r = zpf_archive_run_volumes(in.c_str(), (dir / "split.7z").c_str(), kItems, 2, &o, nullptr,
                                      ZPF_ARCHIVE_MODE_ADD, "100K", &cb);
  std::string problem = r ? said("zpf_archive_run_volumes", r)
                        : !fs::exists(dir / "split.7z.003") ? "fewer than three volumes"
                                                            : extract(first, x, extracting(1), cb);
  if (std::string d = differ(want, tree(x)); problem.empty() && !d.empty())
    problem = "extracted:" + d;
  row("FM.ADD.VOLUMES", "split a 7z into volumes, extract from the first", problem);
  if (r)
    return;
  const Tree before = tree(dir);
  const char *gone[] = {"a.txt"};
  int64_t caps = -1, reason = -1;
  View v;
  problem = v.open(first);
  if (problem.empty() && (r = zpf_operation_mutation_probe(v.id, &cb.read, &caps, &reason)))
    problem = said("zpf_operation_mutation_probe", r);
  if (problem.empty() && (caps || !reason))
    problem = "the probe gave capabilities " + std::to_string(caps) + ", reason " + std::to_string(reason);
  if (problem.empty() && !zpf_operation_mutation_delete(v.id, gone, 1, &cb))
    problem = "a delete inside the volumes succeeded";
  if (std::string d = differ(before, tree(dir)); problem.empty() && !d.empty())
    problem = "after the refusal:" + d;
  row("ZPF.VOLSET.NO_UPDATE", "a change to 7z volumes is refused", problem);
}

// FM.ADD.UPDATE_MODE: add a changed file to an existing zip, then synchronize it with its folder after a file
// was removed: each time Python finds the zip holding what the folder holds.
static void update_mode() {
  fs::path dir = work / "update", in = dir / "in", a = dir / "in.zip";
  input(in);
  ZpfmUpdateCallbacks cb = callbacks();
  ZpfArchiveOptions o = archiving("zip");
  std::string problem = create(in, a, o, cb);
  o.replace = ZPF_ARCHIVE_EXISTING_UPDATE;
  const char *changed[] = {"a.txt"};
  for (int sync = 0; sync < 2; sync++) {
    if (sync)
      fs::remove(in / "sub/b.bin");
    else
      put(in / "a.txt", "changed");
    int64_t r = zpf_archive_run_mode(in.c_str(), a.c_str(), sync ? kItems : changed, sync ? 2 : 1, &o, nullptr,
                                     sync ? ZPF_ARCHIVE_MODE_SYNC : ZPF_ARCHIVE_MODE_UPDATE, &cb);
    fs::path x = dir / ("x" + std::to_string(sync));
    if (problem.empty() && r)
      problem = said("zpf_archive_run_mode", r);
    if (problem.empty())
      problem = unpack(a, x);
    if (std::string d = differ(tree(in), tree(x)); problem.empty() && !d.empty())
      problem = "in the zip:" + d;
    row("FM.ADD.UPDATE_MODE", sync ? "synchronize a zip after a file was removed" : "add a changed file to a zip",
        problem);
  }
}

// FM.ADD.DELETE_AFTER: delete the files after compression: they are gone and the zip holds them; then again
// with one unreadable file: every source is kept.
static void delete_after() {
  ZpfArchiveOptions o = archiving("zip");
  ZpfArchiveAdvanced advanced{1, sizeof advanced, 1, 0, 0, 0, 0, 0, 0, 0, 0, nullptr, nullptr};
  for (int locked = 0; locked < 2; locked++) {
    const std::string what = locked ? "with an unreadable file, every source kept" : "delete files after compression";
    if (locked && geteuid() == 0)
      return skip("FM.ADD.DELETE_AFTER", what, "root reads every file");
    fs::path dir = work / ("delete-after-" + std::to_string(locked)), in = dir / "in", a = dir / "in.zip";
    const Tree want = input(in);
    if (locked)
      fs::permissions(in / "sub/b.bin", fs::perms::none);
    ZpfmUpdateCallbacks cb = callbacks();
    int64_t r = zpf_archive_run_advanced(in.c_str(), a.c_str(), kItems, 2, &o, nullptr, ZPF_ARCHIVE_MODE_ADD,
                                         nullptr, &advanced, &cb);
    if (locked)
      fs::permissions(in / "sub/b.bin", fs::perms::owner_read | fs::perms::owner_write, fs::perm_options::add);
    std::string problem = r != (locked ? ZPF_ARCHIVE_CREATED_SOURCES_RETAINED : ZPFM_OK)
                              ? said("zpf_archive_run_advanced", r)
                              : "";
    if (std::string d = differ(locked ? want : Tree{}, tree(in)); problem.empty() && !d.empty())
      problem = "sources:" + d;
    if (!locked && problem.empty())
      problem = unpack(a, dir / "x");
    if (std::string d = differ(want, tree(dir / "x")); !locked && problem.empty() && !d.empty())
      problem = "in the zip:" + d;
    row("FM.ADD.DELETE_AFTER", what, problem);
  }
}

// FM.EXTRACT.RUN: extract everything from a zip's view, then two selected items: exactly those files.
static void extract_run() {
  fs::path dir = work / "extract", a = dir / "in.zip";
  input(dir / "in");
  put(dir / "in/c.txt", "third");
  const Tree all = tree(dir / "in");
  Tree two = all;
  two.erase("c.txt");
  ZpfmUpdateCallbacks cb = callbacks();
  ZpfExtractOptions e = extracting(1);
  View v;
  std::string made = pack(dir / "in", a);
  if (made.empty())
    made = v.open(a);
  for (int n : {0, 2}) {
    fs::path x = dir / ("x" + std::to_string(n));
    fs::create_directories(x);
    std::string problem = made;
    if (int64_t r = problem.empty() ? zpf_operation_read_extract(v.id, n ? kItems : nullptr, n, x.c_str(), &e, &cb) : 0)
      problem = said("zpf_operation_read_extract", r);
    if (std::string d = differ(n ? two : all, tree(x)); problem.empty() && !d.empty())
      problem = "extracted:" + d;
    row("FM.EXTRACT.RUN", n ? "extract two selected items from a zip" : "extract everything from a zip", problem);
  }
}

// FM.DLG.REPLACE: extract a.txt over an existing a.txt, answering replace, skip and auto rename.
static int64_t choose(void *answer, const ZpfExtractCollision *, int64_t *) { return *(int64_t *)answer; }
static void replace() {
  fs::path dir = work / "replace", a = dir / "in.zip";
  input(dir / "in");
  const char *item[] = {"a.txt"};
  View v;
  std::string made = pack(dir / "in", a);
  if (made.empty())
    made = v.open(a);
  struct {
    int64_t answer;
    const char *what;
    Tree want;
  } answers[] = {{1, "replace", {{"a.txt", "hello"}}},
                 {2, "skip", {{"a.txt", "old"}}},
                 {3, "auto rename", {{"a.txt", "old"}, {"a_1.txt", "hello"}}}};
  for (auto &t : answers) {
    fs::path x = dir / t.what;
    put(x / "a.txt", "old");
    ZpfmUpdateCallbacks cb = callbacks();
    ZpfExtractOptions e = extracting(0);
    e.user = &t.answer;
    e.collision = choose;
    std::string problem = made;
    if (int64_t r = problem.empty() ? zpf_operation_read_extract(v.id, item, 1, x.c_str(), &e, &cb) : 0)
      problem = said("zpf_operation_read_extract", r);
    if (std::string d = differ(t.want, tree(x)); problem.empty() && !d.empty())
      problem = "on disk:" + d;
    row("FM.DLG.REPLACE", std::string("extract over an existing file: ") + t.what, problem);
  }
}

// FM.EXTRACT.ELIM_DUP: extract name.zip, which holds one folder "name", to name/: one "name" folder.
static void elim_dup() {
  fs::path dir = work / "elim-dup", a = dir / "name.zip", x = dir / "x";
  put(dir / "in/name/f.txt", "inside");
  ZpfmUpdateCallbacks cb = callbacks();
  ZpfExtractOptions e = extracting(1);
  e.eliminate_duplicate = 1;
  const char *list[] = {a.c_str()}, *folders[] = {"name"};
  std::string problem = pack(dir / "in", a);
  if (int64_t r = problem.empty() ? zpf_extract_batch(list, 1, x.c_str(), folders, &e, &cb) : 0)
    problem = said("zpf_extract_batch", r);
  if (std::string d = differ({{"name", "<folder>"}, {"name/f.txt", "inside"}}, tree(x)); problem.empty() && !d.empty())
    problem = "extracted:" + d;
  row("FM.EXTRACT.ELIM_DUP", "extract name.zip, holding one folder name, to name/", problem);
}

// FM.EXTRACT.MULTI: extract two zips and a file that is not an archive in one run: both are extracted, and the
// third is reported.
static void multi() {
  fs::path dir = work / "multi", a = dir / "a.zip", b = dir / "b.zip", c = dir / "c.zip", x = dir / "x";
  const Tree in = input(dir / "in");
  put(c, "not an archive");
  const char *list[] = {a.c_str(), b.c_str(), c.c_str()}, *folders[] = {"a", "b", "c"};
  ZpfmUpdateCallbacks cb = callbacks();
  ZpfExtractOptions e = extracting(1);
  std::string problem = pack(dir / "in", a);
  if (problem.empty())
    problem = pack(dir / "in", b);
  int64_t r = problem.empty() ? zpf_extract_batch(list, 3, x.c_str(), folders, &e, &cb) : 0;
  if (std::string d = differ(in, tree(x / "a")) + differ(in, tree(x / "b")); problem.empty() && !d.empty())
    problem = "extracted:" + d;
  if (problem.empty() && (!r || events.find("c.zip") == std::string::npos))
    problem = said("zpf_extract_batch", r) + "; c.zip was not reported";
  row("FM.EXTRACT.MULTI", "extract two zips and a file that is not an archive", problem);
}

// ZPF.EXTRACT.CANCEL_KEEPS: cancel an extraction at its fourth file, over an existing file: the three finished
// are kept whole, the existing file is untouched, and no temporary folder is left (watch). The file the cancel
// came at may be kept partial, as upstream keeps it.
static void cancel_keeps() {
  fs::path dir = work / "cancel", a = dir / "in.zip", x = dir / "x";
  for (int i = 1; i <= 6; i++)
    put(dir / "in" / ("f" + std::to_string(i)), noise(100000 + i));
  const Tree in = tree(dir / "in");
  put(x / "f6", "existing");
  ZpfmUpdateCallbacks cb = callbacks();
  std::string problem = pack(dir / "in", a);
  const char *list[] = {a.c_str()};
  ZpfExtractOptions e = extracting(1);
  stop_at = 4;
  if (int64_t r = problem.empty() ? zpf_extract_batch(list, 1, x.c_str(), nullptr, &e, &cb) : ZPFM_ERR_ABORTED;
      r != ZPFM_ERR_ABORTED)
    problem = said("zpf_extract_batch", r) + ", not a cancel";
  int whole = 0;
  for (auto &[name, data] : tree(x))
    if (name == "f6" ? data != "existing" : in.count(name) && in.at(name) == data ? !++whole : name != stopped)
      problem += " changed: " + name;
  if (problem.empty() && whole != 3)
    problem = std::to_string(whole) + " files finished, not 3";
  row("ZPF.EXTRACT.CANCEL_KEEPS", "cancel an extraction part way, over an existing file", problem);
}

// FM.TEST.RUN: test a zip, then the same zip with a byte of a.txt changed: it passes, then fails naming a.txt.
static void test_run() {
  fs::path dir = work / "test", a = dir / "in.zip";
  input(dir / "in");
  const char *item[] = {"in.zip"};
  ZpfmUpdateCallbacks cb = callbacks();
  std::string problem = pack(dir / "in", a);
  if (int64_t r = problem.empty() ? zpf_verify_text(dir.c_str(), item, 1, "Test", &cb, nullptr, ignore, nullptr,
                                                    nullptr)
                                  : 0)
    problem = said("testing the zip", r);
  row("FM.TEST.RUN", "test a zip", problem);
  if (!problem.empty())
    return;
  std::string data = read(a);
  data[data.find("hello")] = 'j';
  put(a, data);
  cb = callbacks();
  int64_t r = zpf_verify_text(dir.c_str(), item, 1, "Test", &cb, nullptr, ignore, nullptr, nullptr);
  row("FM.TEST.RUN", "test it with a byte of a.txt changed",
      !r ? "it passed" : events.find("a.txt") == std::string::npos ? said("testing", r) + "; a.txt not named" : "");
}

// FM.CTX.HASH_GENERATE: write in.sha256 for a folder's items: Python's hashlib gives the same sums.
// FM.CTX.HASH_TEST: test that file, then again after a file changed: it passes, then fails.
static void hashes() {
  fs::path in = work / "hash", sums = in / "in.sha256";
  input(in);
  const char *item[] = {"in.sha256"};
  ZpfmUpdateCallbacks cb = callbacks();
  int64_t r = zpf_checksum_generate(in.c_str(), kItems, 2, sums.c_str(), 0, &cb.read, nullptr, ignore);
  row("FM.CTX.HASH_GENERATE", "write in.sha256", r ? said("zpf_checksum_generate", r) : py(kSums, sums, in));
  if (r)
    return;
  r = zpf_checksum_test(in.c_str(), item, 1, &cb.read, nullptr, ignore);
  row("FM.CTX.HASH_TEST", "test in.sha256", r ? said("zpf_checksum_test", r) : "");
  put(in / "a.txt", "changed");
  r = zpf_checksum_test(in.c_str(), item, 1, &cb.read, nullptr, ignore);
  row("FM.CTX.HASH_TEST", "test in.sha256 after a.txt changed", r ? "" : "it passed");
}

// FM.FILE.RENAME, FM.FILE.DELETE, FM.FILE.CREATE_FOLDER inside a 7z made by stock 7-Zip (by 7zpfm when there is
// none) and a zip made by Python: another reader finds the change asked for and the other files identical.
static void change(const std::string &format) {
  fs::path dir = work / ("change-" + format), in = dir / "in", a = dir / ("in." + format);
  Tree want = input(in);
  const std::string made = format == "zip"     ? pack(in, a)
                           : sevenzip.empty() ? create(in, a, archiving("7z"), callbacks())
                                              : seven(in, a);
  int n = 0;
  auto step = [&](const char *id, const std::string &what, auto op) {
    ZpfmUpdateCallbacks cb = callbacks();
    View v;
    fs::path x = dir / ("x" + std::to_string(++n));
    std::string problem = made.empty() ? v.open(a) : made;
    if (int64_t r = problem.empty() ? op(v.id, &cb) : 0)
      problem = said(what, r);
    if (problem.empty())
      problem = unpack(a, x);
    if (std::string d = differ(want, tree(x)); problem.empty() && !d.empty())
      problem = "in the " + format + ":" + d;
    row(id, what + " inside a " + format, problem);
  };
  want["renamed.txt"] = want["a.txt"];
  want.erase("a.txt");
  step("FM.FILE.RENAME", "rename a.txt", [](auto id, auto cb) {
    return zpf_operation_mutation_rename(id, "a.txt", "renamed.txt", cb);
  });
  want.erase("renamed.txt");
  step("FM.FILE.DELETE", "delete renamed.txt", [](auto id, auto cb) {
    const char *gone[] = {"renamed.txt"};
    return zpf_operation_mutation_delete(id, gone, 1, cb);
  });
  want["new"] = "<folder>";
  step("FM.FILE.CREATE_FOLDER", "create a folder",
       [](auto id, auto cb) { return zpf_operation_mutation_create_folder(id, "new", cb); });
}

// FM.FILE.EDIT: take a.txt out of a zip for editing, change it, and write it back: the zip holds the new text.
static void edit() {
  fs::path dir = work / "edit", a = dir / "in.zip", copy = dir / "copy", x = dir / "x";
  Tree want = input(dir / "in");
  want["a.txt"] = "edited";
  fs::create_directories(copy);
  fs::permissions(copy, fs::perms::owner_all);
  ZpfmUpdateCallbacks cb = callbacks();
  View v;
  ZpfExternalFile *file{};
  std::string problem = [&]() -> std::string {
    char path[4096];
    int64_t state = -1, reason = 0;
    if (std::string p = pack(dir / "in", a); !p.empty() || !(p = v.open(a)).empty())
      return p;
    if (int64_t r = zpf_external_stage(v.id, "a.txt", copy.c_str(), ZPF_OPEN_PURPOSE_TEXT, &cb, &file, nullptr,
                                       nullptr, nullptr, 0))
      return said("zpf_external_stage", r);
    if (int64_t r = zpf_external_path(file, path, sizeof path); r < 0 || r > int64_t(sizeof path))
      return said("zpf_external_path", r);
    put(path, "edited");
    if (int64_t r = zpf_external_check(file, &cb.read, &state, nullptr, nullptr, nullptr, 0))
      return said("zpf_external_check", r);
    if (state != ZPF_EXTERNAL_CHANGED)
      return "the edited copy was not seen as changed";
    if (int64_t r = zpf_external_writeback(file, v.id, "a.txt", &cb, &reason, nullptr, nullptr, nullptr, 0))
      return said("zpf_external_writeback", r) + ", reason " + std::to_string(reason);
    if (int64_t r = zpf_external_remove(file, nullptr, nullptr, nullptr, 0))
      return said("zpf_external_remove", r);
    if (std::string p = unpack(a, x); !p.empty())
      return p;
    std::string d = differ(want, tree(x));
    return d.empty() ? "" : "in the zip:" + d;
  }();
  if (file)
    zpf_external_free(file);
  row("FM.FILE.EDIT", "edit a.txt in a zip and write it back", problem);
}

// FM.FILE.COMMENT: a comment on a zip item and on a file on disk each reads back, the zip's by Python too.
static void comment() {
  fs::path dir = work / "comment", in = dir / "in", a = dir / "in.zip";
  input(in);
  ZpfmUpdateCallbacks cb = callbacks();
  View v;
  char text[64] = "";
  std::string problem = [&]() -> std::string {
    if (std::string p = pack(in, a); !p.empty() || !(p = v.open(a)).empty())
      return p;
    if (int64_t r = zpf_operation_mutation_comment(v.id, "a.txt", "zip note", &cb))
      return said("zpf_operation_mutation_comment", r);
    if (std::string p = v.open(a); !p.empty())
      return p;
    if (int64_t r = zpf_operation_comment_get(v.id, "a.txt", text, sizeof text, &cb.read); r < 0)
      return said("zpf_operation_comment_get", r);
    return text != std::string("zip note") ? "read back: " + std::string(text) : py(kComment, a, "zip note");
  }();
  row("FM.FILE.COMMENT", "comment on a zip item", problem);
  int64_t error = 0, r = zpf_mutate_comment_set(in.c_str(), "a.txt", "disk note", &error);
  text[0] = 0;
  if (!r)
    r = zpf_mutate_comment(in.c_str(), "a.txt", text, sizeof text, &error);
  row("FM.FILE.COMMENT", "comment on a file on disk",
      r < 0 ? said("zpf_mutate_comment", r) : text == std::string("disk note") ? "" : "read back: " + std::string(text));
}

// ZPF.RAR.READ_ONLY: extract tests/sample.rar, compared with its known sizes and CRC-32s; a change to a copy of it
// is refused, and the copy stays as it was.
static void rar() {
  fs::path dir = work / "rar", a = dir / "sample.rar", x = dir / "x";
  fs::create_directories(dir);
  fs::copy_file(sample, a);
  const std::string before = read(a);
  ZpfmUpdateCallbacks cb = callbacks();
  std::string problem = extract(a, x, extracting(1), cb), got;
  for (auto &[name, data] : tree(x)) {
    char line[256];
    snprintf(line, sizeof line, " %s %zu %08X", name.c_str(), data.size(), unsigned(crc32(data)));
    got += line;
  }
  if (problem.empty() && got != " testfile.jpg 220 DA70B16C testfile.png 87 AFB0AC62")
    problem = "extracted:" + got;
  row("ZPF.RAR.READ_ONLY", "extract sample.rar", problem);
  const char *gone[] = {"testfile.png"};
  View v;
  problem = v.open(a);
  if (problem.empty() && !zpf_operation_mutation_delete(v.id, gone, 1, &cb))
    problem = "a delete inside the rar succeeded";
  if (problem.empty() && read(a) != before)
    problem = "the rar changed";
  row("ZPF.RAR.READ_ONLY", "a change to a rar is refused", problem);
}

// FM.FILE.COPY_TO, FM.FILE.MOVE_TO: copy, then move, a folder with subfolders, a link and an executable file:
// the same content, link and permissions arrive, and after the move the source is gone.
static void copy_move() {
  fs::path dir = work / "copy", from = dir / "from", t = from / "t";
  input(t);
  put(t / "run.sh", "#!/bin/sh\n");
  fs::permissions(t / "run.sh", fs::perms::owner_all | fs::perms::group_read | fs::perms::group_exec);
  fs::permissions(t / "sub/b.bin", fs::perms::owner_read);
  fs::create_symlink("sub/b.bin", t / "link");
  const Tree want = tree(from, true);
  const char *items[] = {"t"};
  for (int move = 0; move < 2; move++) {
    fs::path to = dir / (move ? "moved" : "copied");
    ZpfmUpdateCallbacks cb = callbacks();
    int64_t r = transfer(nullptr, from.c_str(), items, 1, to, move ? ZPFM_TRANSFER_MOVE : 0, cb);
    std::string d = r ? said("zpf_transfer_run", r) : differ(want, tree(to, true));
    if (d.empty() && move && fs::exists(fs::symlink_status(t)))
      d = "the source is still there";
    row(move ? "FM.FILE.MOVE_TO" : "FM.FILE.COPY_TO", move ? "move a folder" : "copy a folder", d);
  }
}

// A folder on another disk than work's, for a move that has to copy; empty when there is none. macOS: a disk image,
// attached in work. Linux: shared memory.
struct OtherDisk {
  fs::path dir;
  OtherDisk() {
#ifdef __APPLE__
    const fs::path image = work / "other.dmg", at = work / "other-disk";
    fs::create_directory(at);
    if (helper("hdiutil create -quiet -size 10m -fs APFS -volname zpf-actions " + q(image.string()) +
                   " && hdiutil attach -quiet -nobrowse -mountpoint " + q(at.string()) + " " + q(image.string()),
               "hdiutil").empty())
      dir = at;
#else
    struct stat here{}, there{};
    char made[] = "/dev/shm/zpf-actions-XXXXXX";
    if (!stat(work.c_str(), &here) && !stat("/dev/shm", &there) && here.st_dev != there.st_dev && mkdtemp(made))
      dir = made;
#endif
  }
  ~OtherDisk() {
    if (dir.empty())
      return;
#ifdef __APPLE__
    helper("hdiutil detach -quiet -force " + q(dir.string()), "hdiutil");
#else
    std::error_code e;
    fs::remove_all(dir, e);
#endif
  }
};

// FM.FILE.MOVE_TO, ZPF.TRANSFER.MOVE_PARTIAL_KEEPS: move a folder holding an unreadable file: on one disk it is
// renamed, that file with it; to another disk nothing is deleted, and that file is named.
static void move_partial() {
  const char *whole = "move a folder holding an unreadable file on one disk",
             *kept = "move a folder holding an unreadable file to another disk";
  const OtherDisk disk;
  for (int other = 0; other < 2; other++) {
    const char *id = other ? "ZPF.TRANSFER.MOVE_PARTIAL_KEEPS" : "FM.FILE.MOVE_TO", *what = other ? kept : whole;
    if (geteuid() == 0) {
      skip(id, what, "root reads every file");
      continue;
    }
    if (other && disk.dir.empty()) {
      skip(id, what, "there is no other disk to use");
      continue;
    }
    fs::path dir = work / (other ? "move-partial" : "move-whole"), from = dir / "from",
             to = (other ? disk.dir : dir) / "to", locked = "t/locked.txt";
    input(from / "t");
    put(from / locked, "locked");
    const Tree want = tree(from);
    fs::permissions(from / locked, fs::perms::none);
    const char *items[] = {"t"};
    ZpfmUpdateCallbacks cb = callbacks();
    int64_t r = transfer(nullptr, from.c_str(), items, 1, to, ZPFM_TRANSFER_MOVE, cb);
    const fs::path holds = other ? from : to;
    std::error_code e;
    fs::permissions(holds / locked, fs::perms::owner_read | fs::perms::owner_write, e);
    const std::string d = differ(want, tree(holds));
    row(id, what,
        !d.empty()                       ? (other ? "in the source:" : "in the destination:") + d
        : !other && r                    ? said("zpf_transfer_run", r)
        : !other && !fs::is_empty(from)  ? "the source is still there"
        : other && !r                    ? "it reported success"
        : other && events.find("locked.txt") == std::string::npos
            ? said("zpf_transfer_run", r) + "; locked.txt not named"
            : "");
  }
}

// ZPF.TRANSFER.SELF_FOLDER: a copy of a folder into its own subfolder is refused before it starts: the
// destination is classified as inside the folder, and the copy itself writes nothing.
static void self_folder() {
  fs::path dir = work / "self", inside = dir / "t/sub";
  input(dir / "t");
  const Tree before = tree(dir);
  const char *items[] = {"t"};
  ZpfTransferTarget target{sizeof target, inside.c_str(), dir.c_str(), nullptr, items, 1, 1};
  int64_t kind = 0;
  char path[4096];
  int64_t r = zpf_transfer_target(&target, &kind, path, sizeof path);
  ZpfmUpdateCallbacks cb = callbacks();
  int64_t ran = transfer(nullptr, dir.c_str(), items, 1, inside, 0, cb);
  const std::string d = differ(before, tree(dir));
  row("ZPF.TRANSFER.SELF_FOLDER", "copy a folder into its own subfolder",
      r < 0                       ? said("zpf_transfer_target", r)
      : kind != ZPF_TARGET_INSIDE ? "the destination was classified as kind " + std::to_string(kind)
      : !ran                      ? "the copy ran"
      : d.empty()                 ? ""
                                  : "written:" + d);
}

// ZPF.TRANSFER.MOVE_OUT_OF_ARCHIVE: move two items out of a zip: they are on disk and gone from the zip.
static void move_out() {
  fs::path dir = work / "move-out", in = dir / "in", a = dir / "in.zip", to = dir / "to", x = dir / "x";
  const Tree moved = input(in);
  put(in / "c.txt", "third");
  ZpfmUpdateCallbacks cb = callbacks();
  View v;
  std::string problem = [&]() -> std::string {
    if (std::string p = pack(in, a); !p.empty() || !(p = v.open(a)).empty())
      return p;
    if (int64_t r = transfer(v.id, "", kItems, 2, to, ZPFM_TRANSFER_MOVE, cb))
      return said("zpf_transfer_run", r);
    if (std::string d = differ(moved, tree(to)); !d.empty())
      return "on disk:" + d;
    if (std::string p = unpack(a, x); !p.empty())
      return p;
    std::string d = differ({{"c.txt", "third"}}, tree(x));
    return d.empty() ? "" : "in the zip:" + d;
  }();
  row("ZPF.TRANSFER.MOVE_OUT_OF_ARCHIVE", "move two items out of a zip", problem);
}

// FM.FILE.RENAME, FM.FILE.CREATE_FOLDER, FM.FILE.CREATE_FILE on disk: each is done, then refused onto a name
// that exists, which stays as it was.
static void disk_changes() {
  fs::path dir = work / "disk";
  put(dir / "a.txt", "a");
  put(dir / "taken.txt", "taken");
  put(dir / "taken/kept.txt", "kept");
  struct {
    const char *id, *what;
    int64_t op;
    const char *name, *new_name, *clash, *clash_new;
  } steps[] = {{"FM.FILE.RENAME", "rename a file", ZPFM_MUTATE_RENAME, "a.txt", "b.txt", "b.txt", "taken.txt"},
               {"FM.FILE.CREATE_FOLDER", "create a folder", ZPFM_MUTATE_CREATE_FOLDER, "new", nullptr, "taken",
                nullptr},
               {"FM.FILE.CREATE_FILE", "create a file", ZPFM_MUTATE_CREATE_FILE, "new.txt", nullptr, "taken.txt",
                nullptr}};
  for (auto &s : steps) {
    const std::string made = s.new_name ? s.new_name : s.name;
    int64_t error = 0, r = zpf_mutate_path(dir.c_str(), s.op, s.name, s.new_name, &error);
    const Tree done = tree(dir);
    int64_t again = r ? r : zpf_mutate_path(dir.c_str(), s.op, s.clash, s.clash_new, &error);
    const std::string d = differ(done, tree(dir));
    row(s.id, std::string(s.what) + " on disk, then onto a name that exists",
        r                    ? said("zpf_mutate_path", r)
        : !done.count(made) ? made + " is not there"
        : !again             ? "the second was not refused"
        : d.empty()          ? ""
                             : "after the refusal:" + d);
  }
}

// FM.FILE.DELETE_PERMANENT: delete a folder holding a link to a folder outside it: the folder is gone, and what
// the link led to is intact.
static void delete_permanent() {
  fs::path dir = work / "delete-permanent", f = dir / "in/f";
  const Tree outside = input(dir / "outside");
  put(f / "a.txt", "a");
  fs::create_directory_symlink(dir / "outside", f / "link");
  const char *names[] = {"f"};
  ZpfmUpdateCallbacks cb = callbacks();
  int64_t r = zpf_delete_items((dir / "in").c_str(), names, 1, &cb);
  const std::string d = differ(outside, tree(dir / "outside"));
  row("FM.FILE.DELETE_PERMANENT", "delete a folder holding a link to a folder outside it",
      r                                ? said("zpf_delete_items", r)
      : fs::exists(fs::symlink_status(f)) ? "the folder is still there"
      : d.empty()                      ? ""
                                       : "outside:" + d);
}

// FM.FILE.SPLIT, FM.FILE.COMBINE: split a file into 100 KB parts, then combine them: the parts hold the file in
// order, and the combined file is identical.
static void split_combine() {
  fs::path dir = work / "split", file = dir / "in/big.bin", parts = dir / "parts", joined = dir / "joined";
  const std::string data = noise(250000);
  put(file, data);
  ZpfmUpdateCallbacks cb = callbacks();
  int64_t count = 0, total = 0;
  int64_t r = zpf_file_parts_run(file.c_str(), "100K", parts.c_str(), &cb, &count, &total);
  std::string all;
  for (auto &[name, part] : tree(parts))
    all += part;
  row("FM.FILE.SPLIT", "split a file into 100 KB parts",
      r                ? said("zpf_file_parts_run", r)
      : count != 3     ? std::to_string(count) + " parts, not 3"
      : all != data    ? "the parts do not hold the file"
                       : "");
  if (!r)
    r = zpf_file_parts_run((parts / "big.bin.001").c_str(), nullptr, joined.c_str(), &cb, &count, &total);
  row("FM.FILE.COMBINE", "combine the parts",
      r ? said("zpf_file_parts_run", r) : read(joined / "big.bin") == data ? "" : "the combined file differs");
}

// FM.FILE.LINK: make a symbolic and a hard link to a file: both lead to it.
static void links() {
  fs::path dir = work / "link", file = dir / "f.txt";
  put(file, "target");
  int64_t s = zpf_link_create(dir.c_str(), "soft", "f.txt", ZPF_LINK_SYMBOLIC);
  int64_t h = zpf_link_create(dir.c_str(), "hard", "f.txt", ZPF_LINK_HARD);
  row("FM.FILE.LINK", "make a symbolic and a hard link",
      s   ? said("making the symbolic link", s)
      : h ? said("making the hard link", h)
      : !fs::is_symlink(dir / "soft") || read(dir / "soft") != "target" ? "the symbolic link does not lead to the file"
      : !fs::equivalent(dir / "hard", file)                             ? "the hard link is not the file"
                                                                        : "");
}

// ZPF.SAFETY.CONFINED_EXTRACT: extract a tar and a zip whose items lead out of the destination: nothing is
// written outside it. The absolute path and the link lead into this check's own folder, never elsewhere.
// ZPF.SAFETY.PERMISSIONS: the tar's setuid file comes out without the bit.
static void confined() {
  fs::path dir = work / "confined", in = dir / "in", dest = dir / "dest", tar = in / "evil.tar", zip = in / "evil.zip";
  fs::create_directories(in);
  fs::create_directories(dir / "outside");
  const char *list[] = {tar.c_str(), zip.c_str()};
  ZpfmUpdateCallbacks cb = callbacks();
  ZpfExtractOptions e = extracting(1);
  std::string problem = py(kEvil, in, dir / "outside"), escaped;
  if (problem.empty())
    zpf_extract_batch(list, 2, dest.c_str(), nullptr, &e, &cb); // the items refused fail it
  for (auto &[name, data] : tree(dir))
    if (name.rfind("in", 0) && name.rfind("dest", 0) && name != "outside")
      escaped += " " + name;
  row("ZPF.SAFETY.CONFINED_EXTRACT", "extract items leading out of the destination",
      !problem.empty() ? problem : escaped.empty() ? "" : "written outside:" + escaped);
  std::error_code ec;
  const fs::perms p = fs::status(dest / "suid", ec).permissions();
  row("ZPF.SAFETY.PERMISSIONS", "extract a tar item stored as setuid",
      !problem.empty() ? problem
      : ec             ? "suid was not extracted" + events
      : (p & (fs::perms::set_uid | fs::perms::set_gid | fs::perms::sticky_bit)) != fs::perms::none ? "it kept the bit"
                                                                                                   : "");
}

// ZPF.SAFETY.OPEN_ASK: opening with the system asks about a script, allows a document, and refuses a name padded
// with spaces and one with a direction character.
static void open_ask() {
  struct {
    const char *name;
    int64_t want;
  } names[] = {{"run.sh", ZPF_OPEN_CONFIRM},
               {"notes.txt", ZPF_OPEN_ALLOW},
               {"notes.txt          .sh", ZPF_OPEN_REFUSE},
               {"\xE2\x80\xAEtxt.sh", ZPF_OPEN_REFUSE}};
  std::string problem;
  for (auto &n : names) {
    int64_t reasons = 0, got = zpf_open_safety(n.name, ZPF_OPEN_PURPOSE_DESKTOP, 0100644, 0, &reasons);
    if (got != n.want)
      problem += " " + std::string(n.name) + " gave " + std::to_string(got);
  }
  row("ZPF.SAFETY.OPEN_ASK", "a script, a document, a name padded with spaces, a direction character", problem);
}

// ZPF.SAFETY.QUARANTINE: everything extracted from a quarantined zip is quarantined (macOS).
static void quarantine() {
  const char *what = "extract a quarantined zip", *mail = "a mail attachment of a quarantined zip";
#ifndef __APPLE__
  skip("ZPF.SAFETY.QUARANTINE", what, "macOS only");
  skip("FM.CTX.EMAIL", mail, "macOS only");
#else
  fs::path dir = work / "quarantine", a = dir / "in.zip", x = dir / "x";
  const Tree in = input(dir / "in");
  const char value[] = "0081;5f5e1000;suite;";
  std::string problem = pack(dir / "in", a), missing;
  if (problem.empty() && setxattr(a.c_str(), "com.apple.quarantine", value, sizeof value - 1, 0, 0))
    problem = "the zip could not be quarantined";
  ZpfmUpdateCallbacks cb = callbacks();
  if (problem.empty())
    problem = extract(a, x, extracting(1), cb);
  for (auto &[name, data] : in)
    if (getxattr((x / name).c_str(), "com.apple.quarantine", nullptr, 0, 0, XATTR_NOFOLLOW) <= 0)
      missing += " " + name;
  row("ZPF.SAFETY.QUARANTINE", what, !problem.empty() ? problem : missing.empty() ? "" : "not quarantined:" + missing);
  // FM.CTX.EMAIL: the archive Compress and email attaches is given the quarantine of what it holds.
  const char *item[] = {"in.zip"};
  char kept[4200] = "", failed[4096] = "", got[64] = "";
  int64_t error = 0, r = zpf_attachment_quarantine(dir.c_str(), item, 1, kept, sizeof kept, failed, sizeof failed,
                                                   &error, nullptr, nullptr);
  put(dir / "mail.7z", "attachment");
  int64_t marked = r < 0 ? 0 : zpf_attachment_quarantine_mark((dir / "mail.7z").c_str(), kept, &error);
  const std::string given(got, size_t(std::max<ssize_t>(0, getxattr((dir / "mail.7z").c_str(), "com.apple.quarantine",
                                                                       got, sizeof got, 0, XATTR_NOFOLLOW))));
  row("FM.CTX.EMAIL", mail,
      !problem.empty()  ? problem
      : r < 0           ? said("zpf_attachment_quarantine", r) + " " + failed
      : marked          ? said("zpf_attachment_quarantine_mark", marked)
      : given != value  ? "the attachment's quarantine: " + given
                        : "");
#endif
}

// ZPF.NAMES.BYTES: accented, Chinese and emoji names, and on Linux one that is not UTF-8, through create and
// extract in 7z, zip and tar: the names come back identical.
static void names_bytes() {
#ifdef __APPLE__
  skip("ZPF.NAMES.BYTES", "a name that is not UTF-8", "Linux only");
#endif
  for (const char *f : {"7z", "zip", "tar"}) {
    fs::path dir = work / ("names-" + std::string(f)), in = dir / "in", a = dir / ("names." + std::string(f));
    for (std::string n : {"\xC3\xA9t\xC3\xA9", "\xE4\xB8\xAD\xE6\x96\x87", "\xF0\x9F\x98\x80", "not-utf8-\xFF"})
#ifdef __APPLE__
      if (n.back() != '\xFF')
#endif
        put(in / "names" / (n + ".txt"), n);
    const Tree want = tree(in);
    const char *items[] = {"names"};
    ZpfmUpdateCallbacks cb = callbacks();
    ZpfArchiveOptions o = archiving(f);
    int64_t r = zpf_archive_run(in.c_str(), a.c_str(), items, 1, &o, &cb);
    std::string problem = r ? said("zpf_archive_run", r) : extract(a, dir / "x", extracting(1), cb);
    if (std::string d = differ(want, tree(dir / "x")); problem.empty() && !d.empty())
      problem = "extracted:" + d;
    row("ZPF.NAMES.BYTES", std::string("names through a ") + f, problem);
  }
}

// ZPF.PATHS.LONG: copy, archive (as a tar, the quickest) and extract, then delete, a folder 100 deep whose path
// is over 5,000 bytes. Python makes it, and finds the file at its bottom in each copy: std::filesystem cannot
// reach it.
static void paths_long() {
  fs::path dir = work / "long", in = dir / "in", copy = dir / "copy", a = dir / "deep.tar", x = dir / "x";
  fs::create_directories(in);
  const std::string top = "000" + std::string(50, '-');
  const char *items[] = {top.c_str()}, *names[] = {"copy", "x", "in"};
  ZpfmUpdateCallbacks cb = callbacks();
  ZpfArchiveOptions o = archiving("tar");
  std::string problem = [&]() -> std::string {
    if (std::string p = py(kDeep, in, "make"); !p.empty())
      return p;
    if (int64_t r = transfer(nullptr, in.c_str(), items, 1, copy, 0, cb))
      return said("copying", r);
    if (std::string p = py(kDeep, copy, "check"); !p.empty())
      return "the copy is not whole: " + p;
    if (int64_t r = zpf_archive_run(in.c_str(), a.c_str(), items, 1, &o, &cb))
      return said("archiving", r);
    if (std::string p = extract(a, x, extracting(1), cb); !p.empty())
      return p;
    if (std::string p = py(kDeep, x, "check"); !p.empty())
      return "the extracted folder is not whole: " + p;
    if (int64_t r = zpf_delete_items(dir.c_str(), names, 3, &cb))
      return said("deleting", r);
    return fs::exists(copy) || fs::exists(x) || fs::exists(in) ? "a deleted folder is still there" : "";
  }();
  row("ZPF.PATHS.LONG", "copy, archive, extract and delete a folder 100 deep", problem);
}

// FM.DLG.REPLACE: copy a folder into one that holds some of its names, answering replace, skip or auto rename for
// the file that meets a file: folders merge and the files are as answered; a move that skipped one leaves it alone
// in the source, and says nothing of it, as upstream's. Then out of a zip over a file: replace, and a move answered skip, which keeps the member.
static int64_t reply(void *answer, const ZpfTransferCollision *) { return *(int64_t *)answer; }
static void transfer_ask() {
  fs::path dir = work / "transfer-ask", from = dir / "from", a = dir / "t.zip";
  input(from / "t");
  const Tree source = tree(from);
  const char *items[] = {"t"}, *file[] = {"a.txt"};
  struct {
    int64_t answer, flags;
    const char *what;
    Tree clash;
  } runs[] = {{ZPF_TRANSFER_REPLACE_ITEM, 0, "replace", {{"t/a.txt", "hello"}}},
              {ZPF_TRANSFER_SKIP_ITEM, 0, "skip", {{"t/a.txt", "old"}}},
              {ZPF_TRANSFER_RENAME_ITEM, 0, "auto rename", {{"t/a.txt", "old"}, {"t/a_1.txt", "hello"}}},
              {ZPF_TRANSFER_SKIP_ITEM, ZPFM_TRANSFER_MOVE, "skip in a move", {{"t/a.txt", "old"}}}};
  for (auto &run : runs) {
    fs::path to = dir / run.what;
    put(to / "t/a.txt", "old");
    put(to / "t/sub/kept.txt", "kept");
    Tree want = source;
    want["t/sub/kept.txt"] = "kept";
    for (auto &[name, data] : run.clash)
      want[name] = data;
    ZpfmUpdateCallbacks cb = callbacks();
    int64_t r = zpf_transfer_ask(from.c_str(), to.c_str(), items, 1, run.flags, 0, &cb, reply, &run.answer);
    const std::string d = differ(want, tree(to)), s = differ(run.flags ? Tree{{"t", "<folder>"}, {"t/a.txt", "hello"}} : source, tree(from));
    row("FM.DLG.REPLACE", std::string("copy into a folder holding a name: ") + run.what,
        r || !events.empty() ? said("zpf_transfer_ask", r)
        : !d.empty()         ? "in the destination:" + d
        : !s.empty()         ? "in the source:" + s
                             : "");
  }
  const std::string made = pack(from / "t", a);
  for (int move = 0; move < 2; move++) {
    fs::path to = dir / ("out" + std::to_string(move)), x = dir / ("x" + std::to_string(move));
    put(to / "a.txt", "old");
    int64_t answer = move ? ZPF_TRANSFER_SKIP_ITEM : ZPF_TRANSFER_REPLACE_ITEM;
    ZpfmUpdateCallbacks cb = callbacks();
    View v;
    std::string problem = made.empty() ? v.open(a) : made;
    int64_t r = problem.empty() ? zpf_operation_transfer_ask(v.id, "", nullptr, to.c_str(), file, 1,
                                                             move ? ZPFM_TRANSFER_MOVE : 0, &cb, reply, &answer)
                                : 0;
    if (problem.empty() && r != (move ? ZPFM_COMPLETED_SOURCES_RETAINED : ZPFM_OK))
      problem = said("zpf_operation_transfer_ask", r);
    if (problem.empty() && read(to / "a.txt") != (move ? "old" : "hello"))
      problem = "a.txt holds " + read(to / "a.txt");
    if (problem.empty() && move)
      problem = unpack(a, x);
    if (std::string d = differ(tree(from / "t"), tree(x)); problem.empty() && move && !d.empty())
      problem = "in the zip:" + d;
    const std::string what = move ? "move a.txt out of a zip onto one, answering skip"
                                  : "copy a.txt out of a zip onto one, answering replace";
    row("FM.DLG.REPLACE", what, problem);
  }
}

// FM.VIEW.FLAT: copy, then move, Flat View items of a folder on disk into another: each keeps its path, a folder
// selected with an item inside it is taken once, and after the move those sources are gone.
static void flat_transfer() {
  fs::path dir = work / "flat-transfer", from = dir / "from";
  put(from / "top.txt", "top");
  put(from / "one/b.txt", "b");
  put(from / "one/two/c.txt", "c");
  put(from / "one/two/d.txt", "d");
  const Tree source = tree(from), want = {{"one", "<folder>"},     {"one/b.txt", "b"},    {"one/two", "<folder>"},
                                          {"one/two/c.txt", "c"}, {"one/two/d.txt", "d"}};
  const char *items[] = {"one/b.txt", "one/two", "one/two/c.txt"};
  for (int move = 0; move < 2; move++) {
    fs::path to = dir / (move ? "moved" : "copied");
    fs::create_directories(to);
    ZpfmUpdateCallbacks cb = callbacks();
    int64_t r = zpf_flat_transfer(from.c_str(), to.c_str(), items, 3, move ? ZPFM_TRANSFER_MOVE : 0, &cb);
    const std::string d = differ(want, tree(to)),
                      s = differ(move ? Tree{{"one", "<folder>"}, {"top.txt", "top"}} : source, tree(from));
    row("FM.VIEW.FLAT", move ? "move Flat View items on disk" : "copy Flat View items on disk",
        r            ? said("zpf_flat_transfer", r)
        : !d.empty() ? "in the destination:" + d
        : !s.empty() ? "in the source:" + s
                     : "");
  }
}

// FM.PANEL.DND: move a file and a folder a drag staged to where they were dropped; then onto a name that exists,
// and from a path that has gone: both refused, nothing changed.
static void mutate_move() {
  fs::path dir = work / "mutate-move";
  put(dir / "staged/f.txt", "staged");
  put(dir / "staged/folder/g.txt", "g");
  put(dir / "taken.txt", "taken");
  int64_t error = 0, r = zpf_mutate_move((dir / "staged/f.txt").c_str(), (dir / "f.txt").c_str(), &error);
  if (!r)
    r = zpf_mutate_move((dir / "staged/folder").c_str(), (dir / "folder").c_str(), &error);
  const Tree done = tree(dir), want = {{"f.txt", "staged"},      {"folder", "<folder>"},  {"folder/g.txt", "g"},
                                       {"staged", "<folder>"}, {"taken.txt", "taken"}};
  int64_t taken = zpf_mutate_move((dir / "f.txt").c_str(), (dir / "taken.txt").c_str(), &error);
  int64_t gone = zpf_mutate_move((dir / "staged/f.txt").c_str(), (dir / "gone.txt").c_str(), &error);
  const std::string d = differ(want, done), after = differ(done, tree(dir));
  row("FM.PANEL.DND", "move a staged file and folder to the drop, then onto a name that exists",
      r                             ? said("zpf_mutate_move", r)
      : !d.empty()                  ? "moved:" + d
      : taken != ZPFM_ERR_EXISTS    ? said("a move onto taken.txt", taken)
      : gone != ZPFM_ERR_NOT_FOUND  ? said("a move from a path that has gone", gone)
      : !after.empty()              ? "after the refusals:" + after
                                    : "");
}

// FM.FILE.COPY_TO, FM.FILE.MOVE_TO between archives: copy a.txt, then move sub, from a zip's view into a 7z's.
// FM.ADD.INTO_ARCHIVE: copy a file on disk into the 7z. Other readers find both archives as asked each time.
static void archive_transfer() {
  fs::path dir = work / "archive-transfer", zip = dir / "a.zip", sz = dir / "b.7z", disk = dir / "disk";
  const Tree in = input(dir / "in");
  put(disk / "c.txt", "third");
  const char *first[] = {"c.txt"};
  ZpfArchiveOptions o = archiving("7z");
  std::string made = pack(dir / "in", zip);
  if (int64_t r = made.empty() ? zpf_archive_run(disk.c_str(), sz.c_str(), first, 1, &o, nullptr) : 0)
    made = said("zpf_archive_run", r);
  put(disk / "d.txt", "fourth");
  Tree zipped = in, sevened = {{"c.txt", "third"}};
  int n = 0;
  auto step = [&](const char *id, const std::string &what, const char *item, int64_t flags, bool from_disk) {
    ZpfmUpdateCallbacks cb = callbacks();
    View source, target;
    const char *items[] = {item};
    std::string problem = from_disk || !made.empty() ? made : source.open(zip);
    if (problem.empty())
      problem = target.open(sz);
    if (int64_t r = problem.empty() ? zpf_operation_mutation_transfer(from_disk ? nullptr : source.id,
                                                                      from_disk ? disk.c_str() : "", target.id, "",
                                                                      items, 1, flags, &cb)
                                    : 0)
      problem = said("zpf_operation_mutation_transfer", r);
    for (auto &[a, want] : {std::pair{zip, zipped}, std::pair{sz, sevened}}) {
      fs::path x = dir / ("x" + std::to_string(++n));
      if (problem.empty())
        problem = unpack(a, x);
      if (std::string d = differ(want, tree(x)); problem.empty() && !d.empty())
        problem = "in " + a.filename().string() + ":" + d;
    }
    row(id, what, problem);
  };
  sevened["a.txt"] = "hello";
  step("FM.FILE.COPY_TO", "copy a.txt from a zip into a 7z", "a.txt", 0, false);
  for (auto &[name, data] : in)
    if (name.rfind("sub", 0) == 0)
      sevened[name] = data, zipped.erase(name);
  step("FM.FILE.MOVE_TO", "move sub from a zip into a 7z", "sub", ZPFM_TRANSFER_MOVE, false);
  sevened["d.txt"] = "fourth";
  step("FM.ADD.INTO_ARCHIVE", "copy a file on disk into a 7z", "d.txt", 0, true);
}

// FM.FILE.OPEN_OUTSIDE: take a.txt out of a zip as the copy Open Outside hands over: it holds a.txt, and a copy of
// sub, a folder, is refused. FM.FILE.EDIT: a changed copy written back as a.txt: the zip holds the change.
static void scratch_copy() {
  fs::path dir = work / "scratch-copy", a = dir / "in.zip", copy = dir / "copy";
  Tree want = input(dir / "in");
  want["a.txt"] = "changed";
  const char *item[] = {"a.txt"}, *folder[] = {"sub"};
  ZpfmUpdateCallbacks cb = callbacks();
  ZpfExtractOptions e = extracting(1);
  View v;
  std::string made = pack(dir / "in", a);
  if (made.empty())
    made = v.open(a);
  fs::create_directories(copy);
  int64_t r = made.empty() ? zpf_operation_read_extract_scratch(v.id, item, 1, copy.c_str(), &e, &cb) : 0;
  int64_t refused = made.empty() ? zpf_operation_read_extract_scratch(v.id, folder, 1, copy.c_str(), &e, &cb) : 0;
  const std::string d = differ({{"a.txt", "hello"}}, tree(copy));
  row("FM.FILE.OPEN_OUTSIDE", "a scratch copy of a.txt in a zip, then of a folder",
      !made.empty()                     ? made
      : r                               ? said("zpf_operation_read_extract_scratch", r)
      : !d.empty()                      ? "in the copy's folder:" + d
      : refused != ZPFM_ERR_NOT_REGULAR ? said("a copy of the folder sub", refused)
                                        : "");
  put(copy / "a.txt", "changed");
  std::string problem = made;
  if (problem.empty() && (r = zpf_operation_mutation_writeback(v.id, "a.txt", (copy / "a.txt").c_str(), &cb)))
    problem = said("zpf_operation_mutation_writeback", r);
  if (problem.empty())
    problem = unpack(a, dir / "x");
  if (std::string d = differ(want, tree(dir / "x")); problem.empty() && !d.empty())
    problem = "in the zip:" + d;
  row("FM.FILE.EDIT", "write a changed copy back into a zip", problem);
}

// FM.CTX.EXTRACT_TO: extract name.zip's view to "name/" in a folder not yet made, reached through a link: one
// name folder, where the link leads; and the folder an extraction makes is made through a link, never in a link's
// place. FM.EXTRACT.RUN: a '*' in the destination is the archive's name.
static void extract_into() {
  fs::path dir = work / "extract-into", a = dir / "name.zip", real = dir / "real";
  put(dir / "in/name/f.txt", "inside");
  fs::create_directories(real);
  fs::create_directories(dir / "outside");
  fs::create_directory_symlink(real, dir / "via");
  fs::create_directory_symlink(dir / "outside", real / "trap");
  const Tree name = {{"name", "<folder>"}, {"name/f.txt", "inside"}};
  ZpfmUpdateCallbacks cb = callbacks();
  ZpfExtractOptions e = extracting(1);
  e.eliminate_duplicate = 1;
  View v;
  std::string made = pack(dir / "in", a);
  if (made.empty())
    made = v.open(a);
  const fs::path via = dir / "via/new";
  int64_t r = made.empty() ? zpf_operation_read_extract_into(v.id, nullptr, 0, via.c_str(), "name", &e, &cb) : 0;
  std::string d = differ(name, tree(real / "new"));
  row("FM.CTX.EXTRACT_TO", "extract a zip's view to name/ in a new folder through a link",
      !made.empty() ? made : r ? said("zpf_operation_read_extract_into", r) : d.empty() ? "" : "made:" + d);
  char out[4096] = "";
  const int64_t trap = zpf_extract_destination_make(real.c_str(), "trap", &cb, out, sizeof out);
  r = zpf_extract_destination_make((dir / "via/made").c_str(), "leaf", &cb, out, sizeof out);
  const std::string want = (fs::canonical(real) / "made/leaf").string();
  row("FM.CTX.EXTRACT_TO", "make the extraction folder through a link, never in a link's place",
      trap >= 0                      ? "a link in the leaf's place was taken"
      : r < 0                        ? said("zpf_extract_destination_make", r)
      : out != want                  ? "made " + std::string(out) + ", not " + want
      : !fs::is_empty(dir / "outside") ? "something was made where the link leads"
                                     : "");
  const char *list[] = {a.c_str()};
  cb = callbacks();
  r = zpf_extract_batch_text(list, 1, (dir / "batch/*").c_str(), nullptr, &e, &cb, nullptr, nullptr);
  d = differ(name, tree(dir / "batch"));
  row("FM.EXTRACT.RUN", "extract into a folder named '*', the archive's name",
      r ? said("zpf_extract_batch_text", r) : d.empty() ? "" : "extracted:" + d);
}

// FM.ADD.OPTIONS: archive a folder holding a link to a file, storing links as links in a tar, then following them
// into a zip: Python finds the link, then the file's content under the link's name.
static void add_links() {
  fs::path dir = work / "add-links", in = dir / "in";
  put(in / "a.txt", "hello");
  fs::create_symlink("a.txt", in / "link");
  const char *items[] = {"a.txt", "link"};
  for (int64_t store = 1; store >= 0; store--) {
    fs::path a = dir / (store ? "links.tar" : "links.zip"), x = dir / (store ? "x-tar" : "x-zip");
    ZpfArchivePolicy policy{ZPF_ARCHIVE_POLICY_LINKS_VERSION, sizeof policy, 0, store};
    ZpfArchiveOptions o = archiving(store ? "tar" : "zip");
    ZpfmUpdateCallbacks cb = callbacks();
    int64_t r = zpf_archive_run_with_policy(in.c_str(), a.c_str(), items, 2, &o, &policy, &cb);
    const Tree want = store ? tree(in) : Tree{{"a.txt", "hello"}, {"link", "hello"}};
    std::string problem = r ? said("zpf_archive_run_with_policy", r) : unpack(a, x);
    if (std::string d = differ(want, tree(x)); problem.empty() && !d.empty())
      problem = "Python extracted:" + d;
    row("FM.ADD.OPTIONS", store ? "store a link as a link in a tar" : "follow a link into a zip", problem);
  }
}

// FM.CTX.HASH_GENERATE: write a.txt's sum into in.sha256, then add sub's to it: Python's hashlib finds every file's
// sum in it.
static void hash_merge() {
  fs::path in = work / "hash-merge", sums = in / "in.sha256";
  input(in);
  const char *first[] = {"a.txt"}, *second[] = {"sub"};
  ZpfmUpdateCallbacks cb = callbacks();
  int64_t r = zpf_checksum_generate_direct_text(in.c_str(), first, 1, sums.c_str(), 0, &cb, nullptr, ignore, nullptr,
                                                nullptr);
  if (!r)
    r = zpf_checksum_generate_text(in.c_str(), second, 1, sums.c_str(), 1, &cb, nullptr, ignore, nullptr, nullptr);
  row("FM.CTX.HASH_GENERATE", "write a.txt's sum, then add sub's to the file",
      r ? said("writing in.sha256", r) : py(kSums, sums, in));
}

// FM.TOOLS.TEMP_DIR: the scratch store gives private item folders and removes one discarded; Delete Temporary
// Files refuses a running session's folder and deletes an ended one's, asking twice for its recovery copy.
static void scratch_store() {
  const std::string base = (work / "scratch").string();
  ZpfScratch *ended{}, *running{};
  ZpfScratchList *list{};
  int fd = -1;
  char path[4096], root[4096], item[4096], kept[4096], live[4096], message[1024] = "";
  std::string problem = [&]() -> std::string {
    auto failed = [&](const char *call, int64_t r) { return said(call, r) + " " + message; };
    if (int64_t r = zpf_scratch_base_open(base.c_str(), 1, &fd, path, sizeof path, nullptr, nullptr, message,
                                          sizeof message))
      return failed("zpf_scratch_base_open", r);
    close(fd);
    if (int64_t r = zpf_scratch_open(base.c_str(), "store", &ended, nullptr, nullptr, message, sizeof message))
      return failed("zpf_scratch_open", r);
    if (int64_t r = zpf_scratch_open(base.c_str(), "store", &running, nullptr, nullptr, message, sizeof message))
      return failed("zpf_scratch_open", r);
    if (int64_t r = zpf_scratch_root(ended, root, sizeof root); r < 0)
      return failed("zpf_scratch_root", r);
    for (auto [session, at, category] : {std::tuple{ended, item, ZPF_SCRATCH_EXPORTS},
                                         std::tuple{ended, kept, ZPF_SCRATCH_RECOVERY},
                                         std::tuple{running, live, ZPF_SCRATCH_EXPORTS}})
      if (int64_t r = zpf_scratch_item(session, category, at, 4096, nullptr, nullptr, message, sizeof message))
        return failed("zpf_scratch_item", r);
    if (std::string(item).rfind(root, 0) || (fs::status(item).permissions() & fs::perms::mask) != fs::perms::owner_all)
      return std::string(item) + " is not a private folder in " + root;
    put(fs::path(item) / "f.txt", "export");
    put(fs::path(kept) / "doc.txt", "recovery");
    if (int64_t r = zpf_scratch_discard(ended, item, nullptr, nullptr, message, sizeof message))
      return failed("zpf_scratch_discard", r);
    if (fs::exists(item))
      return "the discarded item is still there";
    zpf_scratch_close(ended);
    ended = nullptr;
    if (int64_t r = zpf_scratch_list_open(base.c_str(), "store", "", ZPF_SCRATCH_COL_NAME, 0, 0, &list, nullptr,
                                          nullptr, message, sizeof message))
      return failed("zpf_scratch_list_open", r);
    int64_t done = -1, active = -1;
    for (int64_t i = 0; i < zpf_scratch_list_count(list); i++)
      (zpf_scratch_list_state(list, i) == ZPF_SCRATCH_STATE_ACTIVE ? active : done) = i;
    if (int64_t r = zpf_scratch_list_check(list, &active, 1); r != ZPFM_ERR_ACCESS)
      return said("Delete of the running session's folder", r);
    if (int64_t r = zpf_scratch_list_check(list, &done, 1); r != ZPF_SCRATCH_ASK_KEPT)
      return said("Delete of the ended session's folder", r) + ", not the second question";
    if (int64_t r = zpf_scratch_list_delete(list, &done, 1, nullptr, nullptr))
      return said("zpf_scratch_list_delete", r);
    return fs::exists(kept) ? "the ended session's folder is still there"
           : !fs::exists(live) ? "the running session's item has gone"
                               : "";
  }();
  if (list)
    zpf_scratch_list_close(list);
  for (ZpfScratch *s : {ended, running})
    if (s)
      zpf_scratch_close(s);
  row("FM.TOOLS.TEMP_DIR", "scratch items made and discarded; delete an ended session, not a running one", problem);
}

// FM.DLG.NESTED_UPDATE: a changed zip inside a zip, left without writing it back, keeps its copy for recovery: in
// place, then moved into a recovery folder of the scratch store; each copy holds the change, and the outer zip
// is as it was.
static void nested_keep() {
  fs::path dir = work / "nested-keep", in = dir / "in", outer = dir / "outer.zip";
  Tree want = input(in);
  want.erase("a.txt");
  fs::create_directories(dir / "nest");
  const char *gone[] = {"a.txt"};
  ZpfmUpdateCallbacks cb = callbacks();
  ZpfScratch *store{};
  char folder[4096], path[4096];
  View v;
  std::string problem = pack(in, dir / "nest/inner.zip");
  if (problem.empty())
    problem = pack(dir / "nest", outer);
  const std::string before = read(outer);
  if (problem.empty())
    problem = v.open(outer);
  if (int64_t r = problem.empty() ? zpf_scratch_open((dir / "scratch").c_str(), "store", &store, nullptr, nullptr,
                                                     nullptr, 0)
                                  : 0)
    problem = said("zpf_scratch_open", r);
  if (int64_t r = problem.empty() ? zpf_scratch_item(store, ZPF_SCRATCH_RECOVERY, folder, sizeof folder, nullptr,
                                                     nullptr, nullptr, 0)
                                  : 0)
    problem = said("zpf_scratch_item", r);
  for (int into = 0; into < 2 && problem.empty(); into++) {
    ZpfOperationIdentity *level{}, *now{};
    problem = [&]() -> std::string {
      const char *kept = nullptr;
      if (int64_t r = zpf_operation_read_enter(v.id, "inner.zip", "", &cb.read, &level))
        return said("zpf_operation_read_enter", r);
      if (int64_t r = zpf_operation_identity_hold(level))
        return said("zpf_operation_identity_hold", r);
      if (int64_t r = zpf_operation_mutation_delete(level, gone, 1, &cb))
        return said("zpf_operation_mutation_delete", r);
      if (int64_t r = zpf_operation_identity_current(level, &now))
        return said("zpf_operation_identity_current", r);
      if (int64_t r = into ? zpf_operation_identity_keep_in(now, folder, path, sizeof path, nullptr)
                           : zpf_operation_identity_keep(now, &kept);
          r < 0 || (!into && r))
        return said(into ? "zpf_operation_identity_keep_in" : "zpf_operation_identity_keep", r);
      if (!into)
        snprintf(path, sizeof path, "%s", kept);
      zpf_operation_identity_release(now, 1);
      return "";
    }();
    for (ZpfOperationIdentity *id : {level, now})
      if (id)
        zpf_operation_identity_free(id);
    fs::path x = dir / ("x" + std::to_string(into));
    if (problem.empty())
      problem = unpack(path, x);
    if (std::string d = differ(want, tree(x)); problem.empty() && !d.empty())
      problem = (into ? "in the recovery folder's copy:" : "in the copy kept:") + d;
    std::error_code ec; // the copy kept in place is the user's to remove, with its folder when that is empty then
    if (!into && fs::remove(path, ec))
      fs::remove(fs::path(path).parent_path(), ec);
  }
  if (store)
    zpf_scratch_close(store);
  if (problem.empty() && read(outer) != before)
    problem = "the outer zip changed";
  row("FM.DLG.NESTED_UPDATE", "keep a changed zip inside a zip for recovery, in place and in the scratch store",
      problem);
}

// FM.FILE.LINK: the Link dialog makes a symbolic link through folders it makes, points it elsewhere, and with no
// target removes it; it never turns a file into a link; and it makes a hard link.
static void link_path() {
  fs::path dir = work / "link-path", at = dir / "made/deeper";
  put(dir / "f.txt", "f");
  put(dir / "g.txt", "g");
  int64_t made = zpf_link_create_path(dir.c_str(), "made/deeper/ln", (dir / "f.txt").c_str(), ZPF_LINK_SYMBOLIC);
  const std::string first = made ? "" : read(at / "ln");
  int64_t moved = made ? 0 : zpf_link_retarget(at.c_str(), "ln", (dir / "g.txt").c_str());
  const std::string second = made || moved ? "" : read(at / "ln");
  int64_t file = zpf_link_retarget(dir.c_str(), "f.txt", "g.txt");
  int64_t removed = zpf_link_create_path(dir.c_str(), "made/deeper/ln", "", ZPF_LINK_SYMBOLIC);
  int64_t hard = zpf_link_create_path(dir.c_str(), "hard", "f.txt", ZPF_LINK_HARD);
  row("FM.FILE.LINK", "make a link through new folders, point it elsewhere, remove it; a hard link",
      made                                       ? said("zpf_link_create_path", made)
      : first != "f"                             ? "the link does not lead to f.txt"
      : moved                                    ? said("zpf_link_retarget", moved)
      : second != "g"                            ? "the link does not lead to g.txt"
      : file != ZPFM_ERR_EXISTS                  ? said("pointing the file f.txt elsewhere", file)
      : fs::is_symlink(dir / "f.txt") || read(dir / "f.txt") != "f" ? "f.txt changed"
      : removed                                  ? said("removing the link", removed)
      : fs::exists(fs::symlink_status(at / "ln")) ? "the link is still there"
      : hard                                     ? said("making the hard link", hard)
      : !fs::equivalent(dir / "hard", dir / "f.txt") ? "the hard link is not f.txt"
                                                 : "");
}

// The keys the settings file holds, written by the store as one hexadecimal key and value a line: "\n" and each
// key followed by "\n".
static std::string stored_keys() {
  std::string keys = "\n", file = read(getenv("ZPF_KV_FILE"));
  for (size_t at = 0, end; at < file.size(); at = end + 1) {
    end = std::min(file.find('\n', at), file.size());
    const size_t eq = file.find('=', at);
    if (file[at] != '#' && eq < end) {
      for (size_t i = at; i + 1 < eq; i += 2)
        keys += char(std::stoi(file.substr(i, 2), nullptr, 16));
      keys += "\n";
    }
  }
  return keys;
}
// A choice saved, then read back: r, the first failure of the save and the load; same, whether it read back
// as saved.
static void kept(const char *id, const std::string &what, int64_t r, bool same) {
  row(id, what, r ? said(what, r) : same ? "" : "it read back otherwise");
}

// The remembered choices of the panels and dialogs: each, saved with the settings store's set as a client saves it,
// reads back as the next start reads it.
static void choices() {
  const auto get = zpfm_settings_get;
  const auto set = zpfm_settings_set;
  int64_t modes[2] = {ZPF_LIST_MODE_LIST, ZPF_LIST_MODE_TREE}, got[2] = {};
  int64_t r = zpf_list_modes_save(set, modes); // each read back before kept(), which compares
  r = r ? r : zpf_list_modes_load(get, got);
  kept("FM.VIEW.MODES", "each panel's list mode", r, got[0] == modes[0] && got[1] == modes[1]);
  ZpfToolbars bars{0, 1, 1, 0}, bars_got{1, 0, 0, 1};
  r = zpf_toolbars_save(set, &bars);
  r = r ? r : zpf_toolbars_load(get, &bars_got);
  kept("FM.VIEW.TOOLBARS", "the toolbars", r, !memcmp(&bars, &bars_got, sizeof bars));
  char text[4096] = "";
  r = zpf_panel_path_save(set, 1, work.c_str());
  r = r ? r : std::min<int64_t>(0, zpf_panel_path_load(get, 1, text, sizeof text));
  kept("FM.START.RESTORE", "a panel's folder", r, text == work.string());
  ZpfFlatView flat[2] = {{0, 1}, {0, 0}}, flat_got[2] = {{0, 0}, {0, 1}};
  r = zpf_flat_view_save(set, flat);
  r = r ? r : zpf_flat_view_load(get, flat_got, nullptr);
  kept("FM.VIEW.FLAT", "Flat View in each panel's archives", r, flat_got[0].archive == 1 && flat_got[1].archive == 0);
  int64_t on = 1;
  r = zpf_refresh_setting_save(set, 0);
  r = r ? r : zpf_refresh_setting(get, &on);
  kept("FM.VIEW.AUTO_REFRESH", "Auto Refresh off", r, on == 0);
  ZpfmSetting value{};
  r = zpf_time_format_choose(set, "FM/TimePrecision", 3);
  r = r ? r : get("FM/TimePrecision", zpf_option("FM/TimePrecision")->type, &value, nullptr, 0);
  kept("FM.VIEW.TIME", "the time precision", r, value.number == 3);
  r = zpf_password_show_save(ZPF_PASSWORD_QUESTION_READ, 0, 1, set);
  int64_t shown = r ? 0 : zpf_password_show_load(ZPF_PASSWORD_QUESTION_READ, get);
  kept("FM.DLG.PASSWORD", "Show password", r ? r : std::min<int64_t>(0, shown), shown == 1);
  shown = zpf_external_notice(5000);
  r = zpf_external_notice_hide();
  const bool hidden = zpf_external_notice(5000) == ZPF_EXTERNAL_NOTICE_NONE;
  kept("ZPF.EDIT.CONFIRM_DONE", "the external-file notice hidden", r,
       shown == ZPF_EXTERNAL_NOTICE_SHOW && hidden && zpf_external_notice(500) == ZPF_EXTERNAL_NOTICE_LAUNCHER);
  // The Extract dialog: each option set off its default.
  zpf_extract *extract{}, *extract_got{};
  const int64_t options[][2] = {{ZPF_E_PATH_MODE, 1}, {ZPF_E_OVERWRITE_MODE, 2}, {ZPF_E_SPLIT, 0},
                                {ZPF_E_ELIM_DUP, 1}, {ZPF_E_SHOW_PASSWORD, 0}};
  r = zpf_extract_open(ZPF_EXTRACT_ABI_VERSION, "/", "name", &extract);
  for (auto &o : options)
    r = r ? r : zpf_extract_set(extract, int(o[0]), o[1]);
  r = r ? r : zpf_extract_save(extract, set);
  r = r ? r : zpf_extract_open(ZPF_EXTRACT_ABI_VERSION, "/", "name", &extract_got);
  r = r ? r : zpf_extract_load(extract_got, get);
  bool same = !r;
  for (auto &o : options) {
    int64_t v = -1;
    same = same && !zpf_extract_get(extract_got, int(o[0]), &v) && v == o[1];
  }
  zpf_extract_close(extract);
  zpf_extract_close(extract_got);
  kept("FM.EXTRACT.RUN", "the Extract dialog's options", r, same);
  // The Add dialog: zip, its second level, Show password.
  zpf_compress *add{}, *add_got{};
  int64_t count = 0, zip = -1, level = -1, enabled = 0;
  r = zpf_compress_open(ZPF_COMPRESS_ABI_VERSION, 4, int64_t(1) << 32, &add);
  r = r ? r : zpf_compress_field(add, ZPF_C_FORMAT, &count, &zip, &enabled);
  for (int64_t i = 0; !r && i < count; i++)
    if (const char *c = zpf_compress_choice(add, ZPF_C_FORMAT, i); c && c == std::string("zip"))
      zip = i;
  r = r ? r : zpf_compress_select(add, ZPF_C_FORMAT, zip);
  r = r ? r : zpf_compress_select(add, ZPF_C_LEVEL, 1);
  r = r ? r : zpf_compress_set_flag(add, ZPF_C_FLAG_SHOW_PASSWORD, 1);
  r = r ? r : zpf_compress_save(add, set);
  r = r ? r : zpf_compress_open(ZPF_COMPRESS_ABI_VERSION, 4, int64_t(1) << 32, &add_got);
  r = r ? r : zpf_compress_load(add_got, get);
  int64_t format = -1;
  r = r ? r : zpf_compress_field(add_got, ZPF_C_FORMAT, &count, &format, &enabled);
  r = r ? r : zpf_compress_field(add_got, ZPF_C_LEVEL, &count, &level, &enabled);
  kept("FM.ADD.RUN", "the Add dialog's format, level and Show password", r,
       format == zip && level == 1 && zpf_compress_flag(add_got, ZPF_C_FLAG_SHOW_PASSWORD) == 1);
  zpf_compress_close(add);
  zpf_compress_close(add_got);
  // The histories of the Copy, Add and Extract dialogs: each puts the new entry first.
  const std::string folder = (work / "history").string();
  const char *item[] = {"a.txt"};
  ZpfTransferTarget target{sizeof target, "copies/", folder.c_str(), nullptr, item, 1, 1};
  int64_t kind = 0;
  r = 0;
  std::string want[] = {folder + "/copies/", folder + "/archive.7z", folder + "/out/name/"}, firsts;
  for (int64_t which : {ZPF_HISTORY_COPY, ZPF_HISTORY_ARCHIVE, ZPF_HISTORY_EXTRACT}) {
    ZpfHistory *history{};
    r = r ? r : zpf_history_load(get, which, &history);
    if (!r && which == ZPF_HISTORY_COPY && zpf_transfer_target(&target, &kind, text, sizeof text) > 0)
      r = zpf_history_save_copy(set, history, &target, kind, text);
    if (!r && which == ZPF_HISTORY_ARCHIVE)
      r = zpf_history_save_archive(set, history, folder.c_str(), " archive.7z ");
    if (!r && which == ZPF_HISTORY_EXTRACT)
      r = zpf_history_save_extract(set, history, (folder + "/out").c_str(), "name", -1);
    zpf_history_free(history);
    history = nullptr;
    r = r ? r : zpf_history_load(get, which, &history);
    firsts += std::string(r || !zpf_history_count(history) ? "" : zpf_history_entry(history, 0)) + "|";
    zpf_history_free(history);
  }
  kept("FM.DLG.COPY", "the Copy, Add and Extract dialogs' histories", r,
       firsts == want[0] + "|" + want[1] + "|" + want[2] + "|");
}

// FM.FAV.SET: a folder kept as a bookmark reads back. FM.VIEW.FOLDERS_HISTORY: the folders visited, then the list
// the Folders History window keeps, are saved at Exit, newest first.
static void places() {
  fs::path dir = work / "places", one = dir / "one", two = dir / "two";
  fs::create_directories(one);
  fs::create_directories(two);
  ZpfmCtx *ctx{};
  ZpfmFolder *folder{};
  char text[4096];
  auto place = [&](int64_t kind, int64_t index) {
    ZpfmProp p{};
    const int64_t r = zpfm_places_get(ctx, kind, index, &p, text, sizeof text);
    return r || p.kind != ZPFM_KIND_STR ? "?" : std::string(p.v.str);
  };
  auto saved = [&]() { // the history as the store holds it: "1:", then each path in hexadecimal and ':'
    ZpfmSetting value{};
    return zpfm_settings_get("FM/HistoryV1", ZPFM_SETTING_STRING, &value, text, sizeof text) ? "-" : std::string(text);
  };
  auto hexed = [](const fs::path &p) {
    std::string out;
    for (unsigned char c : p.string())
      out += "0123456789abcdef"[c >> 4], out += "0123456789abcdef"[c & 15];
    return out + ":";
  };
  int64_t r = zpfm_open(nullptr, &ctx);
  r = r ? r : zpfm_folder_open(ctx, one.c_str(), &folder);
  r = r ? r : zpfm_bookmark_set(ctx, 3, folder);
  r = r ? r : zpf_places_save(ctx, ZPFM_PLACES_BOOKMARKS, 4, two.c_str());
  kept("FM.FAV.SET", "a folder kept as Bookmark 3, another as 4", r,
       place(ZPFM_PLACES_BOOKMARKS, 3) == one.string() && place(ZPFM_PLACES_BOOKMARKS, 4) == two.string());
  r = r ? r : zpfm_history_visit(folder);
  r = r ? r : zpf_places_save(ctx, ZPFM_PLACES_HISTORY, -1, two.c_str());
  r = r ? r : zpf_places_history_save(ctx);
  const std::string visited = saved();
  ZpfmProp only{ZPFM_KIND_STR, 0, {}};
  only.v.str = one.c_str();
  r = r ? r : zpfm_history_replace(ctx, &only, 1);
  r = r ? r : zpf_places_history_save(ctx);
  kept("FM.VIEW.FOLDERS_HISTORY", "the folders visited, then the window's list, saved at Exit", r,
       visited == "1:" + hexed(two) + hexed(one) && saved() == "1:" + hexed(one));
  zpfm_close(ctx);
}

// FM.PANEL.COLUMNS: a folder type's columns saved through the public interface read back; and the columns a panel
// hides, sorts by and resizes are those a panel that opens such a folder next shows.
static void columns() {
  fs::path dir = work / "columns";
  put(dir / "a.txt", "a");
  ZpfmCtx *ctx{};
  ZpfmFolder *folder{};
  ZpfView *none{}, *view{}, *again{};
  ZpfmColumnState saved[] = {{ZPFM_ITEM_PROP_NAME, 1, 250}, {ZPFM_ITEM_PROP_SIZE, 1, 80},
                             {ZPFM_ITEM_PROP_MTIME, 0, 120}},
                  got[8]{};
  ZpfViewColumn shown[64], arranged[64], reread[64];
  int64_t count = 0, n = 0, m = 0, s1 = -1, s2 = -1, s3 = -1, id = 0, ascending = 0, id2 = 0, ascending2 = 0;
  int64_t r = zpfm_open(nullptr, &ctx);
  r = r ? r : zpfm_folder_open(ctx, dir.c_str(), &folder);
  r = r ? r : zpfm_folder_columns_save(folder, saved, 3);
  r = r ? r : zpfm_folder_columns_load(folder, got, 8, &count);
  kept("FM.PANEL.COLUMNS", "a folder type's columns", r, count == 3 && !memcmp(saved, got, sizeof saved));
  r = r ? r : zpf_view_new(&none);
  r = r ? r : zpf_view_open(none, folder, &view);
  r = r ? r : zpf_view_toggle(view, folder, ZPF_META_Size, &s1);
  r = r ? r : zpf_view_sort(view, folder, ZPF_META_MTime, ZPFM_SORT_DESC, &s2);
  r = r ? r : zpf_view_columns(view, shown, 64, &n);
  for (int64_t i = 0; i < n && shown[i].visible; i++)
    arranged[i] = shown[i], arranged[i].width = 100 + i, m = i + 1;
  std::reverse(arranged + 1, arranged + m);
  r = r ? r : zpf_view_arrange(view, arranged, m, &s3);
  r = r ? r : s1 ? s1 : s2 ? s2 : s3;
  r = r ? r : zpf_view_columns(view, shown, 64, &n);
  r = r ? r : zpf_view_open(none, folder, &again);
  r = r ? r : zpf_view_columns(again, reread, 64, &count);
  zpf_view_sort_state(view, &id, &ascending);
  zpf_view_sort_state(again, &id2, &ascending2);
  kept("FM.PANEL.COLUMNS", "columns hidden, sorted by and resized, as the next panel opens them", r,
       count == n && !memcmp(shown, reread, size_t(n) * sizeof *shown) && id == ZPF_META_MTime &&
           ascending == ZPFM_SORT_DESC && id2 == id && ascending2 == ascending && m > 1 && shown[0].width == 100 &&
           shown[1].width == 100 + m - 1);
  for (ZpfView *v : {none, view, again})
    if (v)
      zpf_view_free(v);
  zpfm_close(ctx);
}

// FM.TOOLS.OPTIONS: settings of each kind saved, a list, a value and a key's subtree deleted, a page's changes
// committed together, one holding text that is not UTF-8 refused whole, and every setting reset: each time the
// store reads them back as saved, and the settings file holds the keys set, and only them.
static void settings_store() {
  const unsigned char blob[] = {0, 1, 2};
  const char *list[] = {"one", "two"};
  ZpfmSetting number{42, nullptr, nullptr, 0}, flag{1, nullptr, nullptr, 0}, words{0, "h\xC3\xA9llo", nullptr, 0},
      bytes{0, nullptr, blob, 3};
  int64_t r = zpfm_settings_reset(ZPFM_SETTINGS_ALL); // what the checks before saved
  r = r ? r : zpfm_settings_set("Test/Number", ZPFM_SETTING_I64, &number);
  r = r ? r : zpfm_settings_set("Test/Flag", ZPFM_SETTING_BOOL, &flag);
  r = r ? r : zpfm_settings_set("Test/Text", ZPFM_SETTING_STRING, &words);
  r = r ? r : zpfm_settings_set("Test/Sub/Blob", ZPFM_SETTING_BLOB, &bytes);
  r = r ? r : zpfm_settings_list_set("Test/List", list, 2);
  auto value = [](const char *key, int64_t type) {
    char text[256] = "";
    int64_t count = 0;
    ZpfmSetting v{};
    if (type == ZPFM_SETTING_BLOB + 1)
      return zpfm_settings_list_get(key, 1, text, sizeof text, &count) ? std::string("-")
                                                                        : std::to_string(count) + text;
    if (zpfm_settings_get(key, type, &v, text, sizeof text))
      return std::string("-");
    return type == ZPFM_SETTING_BLOB     ? std::string(text, size_t(v.size))
           : type == ZPFM_SETTING_STRING ? text
                                         : std::to_string(v.number);
  };
  auto all = [&]() {
    return value("Test/Number", ZPFM_SETTING_I64) + "|" + value("Test/Flag", ZPFM_SETTING_BOOL) + "|" +
           value("Test/Text", ZPFM_SETTING_STRING) + "|" + value("Test/Sub/Blob", ZPFM_SETTING_BLOB) + "|" +
           value("Test/List", ZPFM_SETTING_BLOB + 1) + "|" + value("Test/A", ZPFM_SETTING_STRING) + "|" +
           value("Test/B", ZPFM_SETTING_BOOL) + "|" + value("Test/C", ZPFM_SETTING_STRING);
  };
  auto file = [](std::string keys) {
    std::string missing, held = stored_keys();
    for (size_t at = 0, end; at < keys.size(); at = end + 1) {
      end = std::min(keys.find(' ', at), keys.size());
      const std::string key = keys.substr(at, end - at);
      missing += held.find("\n" + key + "\n") == std::string::npos ? " " + key : "";
      held.erase(std::min(held.find("\n" + key + "\n"), held.size()), key.size() + 1);
    }
    std::replace(held.begin(), held.end(), '\n', ' ');
    return missing.empty() && held == " " ? "" : "the settings file lacks" + missing + "; holds also" + held;
  };
  std::string problem = r ? said("saving", r) : all() != "42|1|h\xC3\xA9llo|" + std::string("\0\1\2", 3) + "|2two|-|-|-"
                                                    ? "read back " + all()
                                                    : file("Test/Number Test/Flag Test/Text Test/Sub/Blob Test/List");
  r = zpfm_settings_delete("Test/Number", 0);
  r = r ? r : zpfm_settings_delete("Test/Sub", 1);
  ZpfSettingDraft page[] = {{"Test/B", ZPFM_SETTING_BOOL, 1, nullptr, 0}, {"Test/A", ZPFM_SETTING_STRING, 0, "a", 1}},
                  bad[] = {{"Test/C", ZPFM_SETTING_STRING, 0, "\xFF", 1}};
  int64_t done[2] = {}, failed = -1, failure = -1;
  r = r ? r : zpf_settings_commit(page, 2, nullptr, nullptr, done, &failed, &failure);
  int64_t refused = zpf_settings_commit(bad, 1, nullptr, nullptr, done, &failed, &failure);
  if (problem.empty())
    problem = r ? said("deleting and committing", r)
              : !refused || failure != ZPF_SETTINGS_FAILED_UTF8 ? said("a page with text that is not UTF-8", refused)
              : all() != "-|1|h\xC3\xA9llo|-|2two|a|1|-"       ? "after the deletes and the commit, read back " + all()
                                                                : file("Test/Flag Test/Text Test/List Test/A Test/B");
  r = zpfm_settings_reset(ZPFM_SETTINGS_ALL);
  if (problem.empty())
    problem = r                            ? said("zpfm_settings_reset", r)
              : all() != "-|-|-|-|-|-|-|-" ? "after the reset, read back " + all()
                                           : file("");
  row("FM.TOOLS.OPTIONS", "settings saved, deleted, committed and reset", problem);
}

// ZPF.DESKTOP.RECEIVER, FM.OPT.SHELL, FM.OPT.SYSTEM (Linux): register 7zpfm with the desktop; install, then remove,
// Dolphin's service menus; make 7zpfm the default for 7z files, then not. The desktop files, under the HOME the run
// moved here, say each.
static void desktop() {
#ifdef __APPLE__
  skip("ZPF.DESKTOP.RECEIVER", "registration with the Linux desktop", "Linux only");
#else
  const fs::path home = getenv("HOME"), data = home / ".local/share", list = home / ".config/mimeapps.list";
  const fs::path entry = data / "applications/org.7zpfm.desktop", menus = data / "kio/servicemenus";
  const std::string png = "\x89PNG\r\n\x1A\n icon", exe = "/opt/7zpfm test/7zpfm";
  const ZpfDesktopIcon icon{16, png.data(), int64_t(png.size())};
  char message[2048] = "";
  int64_t r = zpf_desktop_register(exe.c_str(), &icon, 1, nullptr, nullptr, message, sizeof message);
  row("ZPF.DESKTOP.RECEIVER", "register 7zpfm with the desktop",
      r ? said("zpf_desktop_register", r) + " " + message
      : read(entry).find("Exec=\"" + exe + "\" -- %f") == std::string::npos ? "the desktop entry's Exec: " + read(entry)
      : read(data / "icons/hicolor/16x16/apps/org.7zpfm.png") != png       ? "the icon differs"
                                                                           : "");
  std::string menu;
  r = zpf_desktop_menu_install(exe.c_str(), &icon, 1, ZPF_CONTEXT_MENU_EXTRACT | ZPF_CONTEXT_MENU_TEST, 1, 1, nullptr,
                               nullptr, message, sizeof message);
  const int64_t installed = zpf_desktop_menu_installed(nullptr, nullptr, message, sizeof message);
  for (auto &[name, data] : tree(menus))
    menu += data;
  int64_t removed = r ? 0 : zpf_desktop_menu_remove(nullptr, nullptr, message, sizeof message);
  row("FM.OPT.SHELL", "install, then remove, Dolphin's service menus",
      r                                                        ? said("zpf_desktop_menu_install", r) + " " + message
      : installed != 1                                         ? said("zpf_desktop_menu_installed", installed)
      : menu.find("--desktop-action") == std::string::npos     ? "the service menus run no action: " + menu
      : removed ? said("zpf_desktop_menu_remove", removed) + " " + message
      : zpf_desktop_menu_installed(nullptr, nullptr, nullptr, 0) ? "a service menu is still installed"
                                                               : "");
  const char *what = "make 7zpfm the default for 7z files, then not";
  if (system("command -v xdg-mime >/dev/null && command -v update-mime-database >/dev/null"))
    return skip("FM.OPT.SYSTEM", what, "no xdg-mime or update-mime-database");
  for (const char *v : {"XDG_CURRENT_DESKTOP", "DESKTOP_SESSION", "KDE_FULL_SESSION", "KDE_SESSION_VERSION",
                        "GNOME_DESKTOP_SESSION_ID", "DBUS_SESSION_BUS_ADDRESS"})
    unsetenv(v); // xdg-mime then writes the configuration folder's mimeapps.list, and nothing of the desktop's
  const std::string line = "application/x-7z-compressed=org.7zpfm.desktop";
  ZpfDesktopChange change{"application/x-7z-compressed", "org.7zpfm.desktop"};
  int64_t done = 0;
  auto defaults = [&]() {
    return zpf_desktop_set_defaults(exe.c_str(), &icon, 1, &change, 1, &done, nullptr, nullptr, nullptr, message,
                                    sizeof message);
  };
  r = defaults();
  const std::string set = read(list);
  change.holder = nullptr;
  removed = r ? 0 : defaults();
  row("FM.OPT.SYSTEM", what,
      r                                         ? said("zpf_desktop_set_defaults", r) + " " + message
      : set.find(line) == std::string::npos     ? "mimeapps.list: " + set
      : removed                                 ? said("taking the default back", removed) + " " + message
      : read(list).find(line) != std::string::npos ? "the default is still there: " + read(list)
                                                : "");
#endif
}

// Many answers compared in one check: each that is not as wanted is named, with what came.
struct Answers {
  std::string wrong;
  void is(const std::string &what, const std::string &got, const std::string &want) {
    if (got != want)
      wrong += (wrong.empty() ? "" : "\n      ") + what + " gave \"" + got + "\", not \"" + want + "\"";
  }
  void is(const std::string &what, int64_t got, int64_t want) { is(what, std::to_string(got), std::to_string(want)); }
};
// The text a call writes into the buffer it is given; a failure's result in brackets.
template <class Call> static std::string words(Call call) {
  std::string out(1 << 16, 0);
  const int64_t r = call(&out[0], int64_t(out.size()));
  return r < 0 ? "(" + std::to_string(r) + ")" : std::string(out.c_str());
}
static std::string str(const char *s) { return s ? s : "(none)"; }
// A setting saved as Options saves it.
static void setting(const char *key, int64_t type, int64_t number, const char *text = nullptr) {
  const ZpfmSetting value{number, text, nullptr, 0};
  if (int64_t r = zpfm_settings_set(key, type, &value))
    throw std::runtime_error(said(std::string("saving ") + key, r));
}

// ZPF.CLI.VERSION_RESET, FM.START.PATH: what each command line asks for: the mode, the error, and where in it the
// argument the error names, the start path, the action and its first path are, then the settings to reset.
static int64_t probe(void *, int64_t, const char *const *argv, int64_t i, int64_t *mode) {
  *mode = 1;
  return !strcmp(argv[i], "--probe") ? 2 : !strcmp(argv[i], "--bad") ? -1 : 0;
}
static void command_line() {
  Answers a;
  auto parse = [&](std::vector<const char *> argv) {
    argv.insert(argv.begin(), "7zpfm");
    ZpfCli c{};
    c.struct_size = sizeof c;
    if (int64_t r = zpf_cli_parse(int64_t(argv.size()), argv.data(), probe, nullptr, &c))
      return said("zpf_cli_parse", r);
    std::string s;
    for (int64_t v : {c.mode, c.error, c.argument, c.start_path, c.action, c.first_path, c.reset_scope})
      s += (s.empty() ? "" : " ") + std::to_string(v);
    return s;
  };
  a.is("no argument", parse({}), "0 0 -1 -1 -1 -1 0");
  a.is("PATH", parse({"/a"}), "0 0 -1 1 -1 -1 0");
  a.is("-- -a", parse({"--", "-a"}), "0 0 -1 2 -1 -1 0");
  a.is("--", parse({"--"}), "0 0 -1 -1 -1 -1 0");
  a.is("--help", parse({"--help"}), "1 0 -1 -1 -1 -1 0");
  a.is("-h", parse({"-h"}), "1 0 -1 -1 -1 -1 0");
  a.is("--version", parse({"--version"}), "2 0 -1 -1 -1 -1 0");
  a.is("--reset-settings local", parse({"--reset-settings", "local"}), "3 0 -1 -1 -1 -1 1");
  a.is("--reset-settings shared", parse({"--reset-settings", "shared"}), "3 0 -1 -1 -1 -1 2");
  a.is("--reset-settings all", parse({"--reset-settings", "all"}), "3 0 -1 -1 -1 -1 3");
  a.is("the client's own option", parse({"--probe", "x"}).substr(2, 1), "0");
  const char *unknown[] = {"7zpfm", "--bogus"};
  ZpfCli c{};
  c.struct_size = sizeof c;
  a.is("--bogus", zpf_cli_parse(2, unknown, nullptr, nullptr, &c), 0);
  a.is("--bogus's error", c.error, ZPF_CLI_ERR_UNKNOWN);
  a.is("--bogus's argument", c.argument, 1);
  const std::string usage = words([](char *o, int64_t n) { return zpf_cli_usage_text(nullptr, nullptr, o, n); });
  const std::string text = words([&](char *o, int64_t n) { return zpf_cli_text(&c, unknown, nullptr, nullptr, o, n); });
  a.is("--bogus named, then the usage", text.find("--bogus") < text.find(usage) && text.find(usage) != text.npos, 1);
  a.is("the usage names --reset-settings", usage.find("--reset-settings") != usage.npos, 1);
  a.is("--reset-settings alone, its error", parse({"--reset-settings"}).substr(2, 1), "1");
  a.is("two modes, their error", parse({"--version", "--reset-settings", "all"}).substr(2, 1), "3");
  a.is("an option the client refuses, its error", parse({"--bad"}).substr(2, 1), "5");
#ifdef __APPLE__
  a.is("--install-dolphin-menu, its error", parse({"--install-dolphin-menu"}).substr(2, 1), "2");
#else
  a.is("--desktop-action", parse({"--desktop-action", "add", "--", "/a", "/b"}), "4 0 -1 -1 2 4 0");
  a.is("--desktop-action without paths, its error", parse({"--desktop-action", "add"}).substr(2, 1), "4");
  a.is("--install-dolphin-menu", parse({"--install-dolphin-menu"}), "5 0 -1 -1 -1 -1 0");
  a.is("--remove-dolphin-menu", parse({"--remove-dolphin-menu"}), "6 0 -1 -1 -1 -1 0");
#endif
  row("ZPF.CLI.VERSION_RESET", "what each command line asks for", a.wrong);
}

// FM.CTX.SYSTEM: what a file manager's selection gives each action: the folder and the items, or why it is refused;
// and the archive types 7zpfm registers for.
static void desktop_selection() {
  fs::path dir = work / "selection";
  put(dir / "a.7z", "a");
  put(dir / "b.7z", "b");
  put(dir / "sub/a.7z", "a");
  mkfifo((dir / "pipe").c_str(), 0600);
  Answers a;
  std::string folder;
  int64_t keep[4] = {}, index = -1;
  auto select = [&](const char *action, std::vector<std::string> names) {
    std::vector<std::string> paths;
    std::vector<const char *> list;
    for (auto &n : names)
      paths.push_back(n[0] == '=' ? n.substr(1) : dir.string() + "/" + n);
    for (auto &p : paths)
      list.push_back(p.c_str());
    char text[4097] = "";
    index = -1;
    int64_t r = zpf_cli_desktop_selection(action, list.data(), int64_t(list.size()), keep, &index, text, sizeof text);
    folder = text;
    return r;
  };
  a.is("Extract of two archives", select("extract", {"a.7z", "b.7z"}), ZPF_CLI_SELECTION_OK);
  a.is("their folder", folder, dir.string());
  a.is("where the first one's name starts", keep[0], int64_t(dir.string().size()) + 2);
  a.is("Test, one gone", select("test", {"gone.7z", "b.7z"}), ZPF_CLI_SELECTION_OK);
  a.is("the one gone is left out", keep[0] == 0 && keep[1] != 0, 1);
  a.is("Test, all gone", select("test", {"gone.7z"}), ZPF_CLI_SELECTION_GONE);
  a.is("Add of one gone", select("add", {"gone.7z"}), ZPF_CLI_SELECTION_NOT_LOCAL);
  a.is("an unknown action", select("burn", {"a.7z"}), ZPF_CLI_SELECTION_UNKNOWN);
  a.is("Open of two", select("open", {"a.7z", "b.7z"}), ZPF_CLI_SELECTION_COUNT);
  a.is("a relative path", select("add", {"a.7z", "=b.7z"}), ZPF_CLI_SELECTION_NOT_LOCAL);
  a.is("the relative path, named", index, 1);
  a.is("Extract of one twice", select("extract", {"a.7z", "a.7z"}), ZPF_CLI_SELECTION_TWICE);
  a.is("Test of a named pipe", select("test", {"pipe"}), ZPF_CLI_SELECTION_SPECIAL);
  a.is("Add from two folders", select("add", {"a.7z", "sub/a.7z"}), ZPF_CLI_SELECTION_ITEMS);
  a.is("the first one's folder", folder, dir.string());
  auto item = [](const char *p) { return words([&](char *o, int64_t n) { return zpf_cli_desktop_item(p, o, n); }); };
  a.is("/t/sub/../a.7z/", item("/t/sub/../a.7z/"), "/t/a.7z");
  a.is("a path that names none", item("/.."), "/");
  a.is("a relative item", item("t"), "(-1)");
  const std::string gone = dir.string() + "/gone.7z";
  a.is("a gone selection's words", words([&](char *o, int64_t n) {
         return zpf_cli_selection_text(ZPF_CLI_SELECTION_GONE, gone.c_str(), nullptr, nullptr, o, n);
       }).find("Cannot find archive") != std::string::npos, 1);
  a.is("Extract keeps one gone", zpf_desktop_selection_keeps("extract", gone.c_str()), 0);
  a.is("Extract keeps one there", zpf_desktop_selection_keeps("extract", (dir / "a.7z").c_str()), 1);
  a.is("Add keeps one gone", zpf_desktop_selection_keeps("add", gone.c_str()), 1);
  a.is("the first type", str(zpf_desktop_archive_type(0)), "application/x-7z-compressed");
  a.is("the first extension", str(zpf_desktop_archive_extension(0)), "7z");
  a.is("zip's identifier", str(zpf_desktop_archive_uti(1)), "public.zip-archive");
  a.is("the type of iso", str(zpf_desktop_archive_type_for("iso")), "application/vnd.efi.iso");
  a.is("the type of txt", str(zpf_desktop_archive_type_for("txt")), "(none)");
  for (int64_t i = 0;; i++) {
    const std::string e = str(zpf_desktop_archive_extension(i));
    if (e == "7z" || e == "dmg" || e == "(none)")
      a.is("a disk image: " + e, zpf_desktop_archive_disk(i), e == "7z" ? 0 : e == "dmg" ? 1 : ZPFM_ERR_INVALID_ARG);
    if (e == "(none)")
      break;
  }
  row("FM.CTX.SYSTEM", "what a file manager's selection gives each action", a.wrong);
}

// ZPF.ADD.EMPTY_NAME, FM.ADD.RUN, FM.EXTRACT.RUN: the names an operation takes, and those proposed for archives and
// for the folders they are extracted into.
static void naming() {
  fs::path dir = work / "names";
  for (const char *f : {"report.txt", "a.b.txt", "names.7z", "x"})
    put(dir / f, "x");
  fs::create_directories(dir / "folder.d");
  Answers a;
  auto check = [](const std::string &s, int64_t rules) { return zpf_name_check(s.data(), int64_t(s.size()), rules); };
  a.is("a name", check("a b", ZPF_NAME_COMPONENT), 0);
  a.is("an empty name", check("", ZPF_NAME_COMPONENT), ZPF_NAME_EMPTY);
  a.is("..", check("..", ZPF_NAME_COMPONENT), ZPF_NAME_DOT);
  a.is("a/b as a name", check("a/b", ZPF_NAME_COMPONENT), ZPF_NAME_SEPARATOR);
  a.is("a NUL", check(std::string("a\0b", 3), ZPF_NAME_COMPONENT), ZPF_NAME_NUL);
  a.is("a/b as a path", check("a/b", ZPF_NAME_PATH), 0);
  a.is("a//b as a path", check("a//b", ZPF_NAME_PATH), ZPF_NAME_SEPARATOR);
  a.is("/a/../b as an absolute path", check("/a/../b", ZPF_NAME_ABSOLUTE), ZPF_NAME_DOT);
  a.is("a as an absolute path", check("a", ZPF_NAME_ABSOLUTE), ZPF_NAME_RELATIVE);
  a.is("a backslash", check("a\\b", ZPF_NAME_NO_BACKSLASH), ZPF_NAME_BACKSLASH);
  a.is("an archive's a:b", check("a:b", ZPF_NAME_ARCHIVE), ZPF_NAME_COLON);
  a.is("an archive's control character", check("a\x01", ZPF_NAME_ARCHIVE), ZPF_NAME_CONTROL);
  a.is("an archive's name not UTF-8", check("a\xFF", ZPF_NAME_ARCHIVE), ZPF_NAME_ENCODING);
  a.is("an unknown rule", check("a", 1 << 20), ZPFM_ERR_INVALID_ARG);
  auto proposed = [&](std::vector<std::string> names, int64_t hash) {
    std::vector<const char *> list;
    for (auto &n : names)
      list.push_back((n = (dir / n).string()).c_str());
    return words([&](char *o, int64_t n) {
      return zpf_archive_default_name(list.data(), int64_t(list.size()), hash, o, n);
    });
  };
  a.is("report.txt's archive", proposed({"report.txt"}, 0), "report");
  a.is("report.txt's checksum file", proposed({"report.txt"}, 1), "report.txt");
  a.is("a.b.txt's archive", proposed({"a.b.txt"}, 0), "a.b.txt");
  a.is("the folder folder.d's archive", proposed({"folder.d"}, 0), "folder.d");
  a.is("the archive of two items of names", proposed({"report.txt", "x"}, 0), "names");
  a.is("the same with names.7z among them", proposed({"names.7z", "x"}, 0), "names_2");
  auto folder = [](const char *s) { return words([&](char *o, int64_t n)
    { return zpf_extract_folder_name(s, o, n); }); };
  for (auto &[name, want] : std::vector<std::pair<const char *, const char *>>{
           {"a.7z", "a"}, {"a.7z.001", "a"}, {"a.part1.rar", "a"}, {"a.part01.rar", "a"}, {"a.tar.gz", "a.tar"},
           {"none", "none~"}, {"a .zip", "a"}, {".zip", "_"}, {"...zip", "_"}})
    a.is(std::string(name) + "'s folder", folder(name), want);
  auto final_path = [](const char *s) {
    return words([&](char *o, int64_t n) { return zpf_archive_final_path("/d/e", s, "7z", o, n); });
  };
  for (auto &[name, want] : std::vector<std::pair<const char *, const char *>>{
           {"x", "/d/e/x.7z"}, {" ../y.zip\t", "/d/y.zip"}, {"/z/x.", "/z/x"}, {"", "(-1)"}, {"f/", "(-1)"},
           {"../../../x", "(-1)"}})
    a.is("the archive typed as \"" + std::string(name) + "\"", final_path(name), want);
  const char *selected[] = {"a/b", "ab", "a", "a", "c/d"};
  int64_t kept[5] = {};
  a.is("the topmost of five", zpf_names_topmost(selected, 5, kept), 3);
  a.is("which", std::to_string(kept[0]) + std::to_string(kept[1]) + std::to_string(kept[2]) + std::to_string(kept[3]) +
                    std::to_string(kept[4]), "01101");
  auto name = [](const char *s, int64_t way) {
    return words([&](char *o, int64_t n) { return zpf_archive_name(s, way, o, n); });
  };
  a.is("100%25 as shown", name("100%25", ZPF_ARCHIVE_NAME_SHOWN), "100%");
  a.is("a name with a / as shown", name("a%2Fb", ZPF_ARCHIVE_NAME_SHOWN), "a/b");
  a.is("the same in a path", name("a%2Fb/c", ZPF_ARCHIVE_NAME_SHOWN), "a_b/c");
  a.is("the item of 100%", name("100%", ZPF_ARCHIVE_NAME_ITEM), "100%25");
  a.is("a name with a / as written", name("a%2Fb", ZPF_ARCHIVE_NAME_WRITTEN), "a_b");
  row("FM.ADD.RUN", "the names taken, and proposed for archives and their folders", a.wrong);
}

// FM.ADD.VOLUMES, FM.ADD.ENCRYPT, FM.ADD.UPDATE_MODE: the volume sizes and passwords the Add dialog takes, and the
// update modes of each format.
static void add_fields() {
  Answers a;
  a.is("650M - CD", zpf_archive_volume_sizes_valid("650M - CD"), ZPFM_OK);
  a.is("10M 5K 100b", zpf_archive_volume_sizes_valid("10M 5K 100b"), ZPFM_OK);
  a.is("0", zpf_archive_volume_sizes_valid("0"), ZPFM_ERR_INVALID_ARG);
  a.is("abc", zpf_archive_volume_sizes_valid("abc"), ZPFM_ERR_INVALID_ARG);
  a.is("a size too large", zpf_archive_volume_sizes_valid("99999999999T"), ZPFM_ERR_INVALID_ARG);
  a.is("the last size, 50K, is small", zpf_archive_volume_size_small("10M 50K"), 50 << 10);
  a.is("the last size, 100K, is not", zpf_archive_volume_size_small("50K 100K"), 0);
  a.is("10M asks for volumes", zpf_archive_volume_split("10M"), 1);
  a.is("- asks for none", zpf_archive_volume_split("-"), 0);
  a.is("nothing asks for none", zpf_archive_volume_split(nullptr), 0);
  a.is("x is no size", zpf_archive_volume_split("x"), ZPFM_ERR_INVALID_ARG);
  const std::string most(99, 'p'), over(100, 'p');
  a.is("zip, not ASCII", zpf_archive_password_check("zip", "ZipCrypto", "\xC3\xA9"), ZPF_ARCHIVE_PASSWORD_ASCII);
  a.is("7z, not ASCII", zpf_archive_password_check("7z", "", "\xC3\xA9"), ZPFM_OK);
  a.is("zip AES, 99 characters", zpf_archive_password_check("zip", "AES256", most.c_str()), ZPFM_OK);
  a.is("zip AES, 100", zpf_archive_password_check("zip", "AES256", over.c_str()), ZPF_ARCHIVE_PASSWORD_TOO_LONG);
  a.is("ZipCrypto, 100", zpf_archive_password_check("zip", "ZipCrypto", over.c_str()), ZPFM_OK);
  a.is("a NUL", zpf_archive_password_check_text(nullptr, nullptr, "a\0b", 3), ZPF_ARCHIVE_PASSWORD_NUL);
  a.is("no NUL", zpf_archive_password_check_text(nullptr, nullptr, "ab", 2), ZPFM_OK);
  a.is("a length below 0", zpf_archive_password_check_text(nullptr, nullptr, "ab", -1), ZPFM_ERR_INVALID_ARG);
  for (const char *f : {"7z", "zip", "gzip", "bzip2", "xz", "tar", "wim"})
    a.is(std::string("update modes of ") + f, zpf_archive_update_modes(f), 15);
  a.is("update modes of rar", zpf_archive_update_modes("rar"), 0);
  row("FM.ADD.VOLUMES", "the volume sizes, passwords and update modes Add takes", a.wrong);
}

// FM.DLG.MEMORY: the memory question's limit field, its range and start, and an answer repeated for the operation.
static void memory_request() {
  Answers a;
  int64_t gb = -1, most = 0, initial = 0, fits = 0;
  for (auto &[text, want] : std::vector<std::pair<const char *, int64_t>>{
           {"4", 4}, {"0", 0}, {"1073741824", 1 << 30}, {"1073741825", -1}, {"", -1}, {"4x", -1}, {"-1", -1}}) {
    const int64_t r = zpf_memory_limit_parse(text, &gb);
    a.is(std::string("the limit \"") + text + "\"", r ? r : gb, want);
  }
  ZpfMemoryRequest q{sizeof q, 6, 4, 16, "", "big.bin", 0};
  auto limits = [&](int64_t ram) {
    q.ram_gb = ram;
    const int64_t r = zpf_memory_request_limits(&q, &most, &initial, &fits);
    return std::to_string(r) + " " + std::to_string(most) + " " + std::to_string(initial) + " " + std::to_string(fits);
  };
  a.is("the range with 4 GB", limits(4), "0 3 6 0");
  a.is("the range with no RAM known", limits(0), "0 64 6 1");
  a.is("the range with 100,000 GB", limits(100000), "0 16384 6 1");
  a.is("the range with 16 GB", limits(16), "0 15 6 1");
  ZpfMemoryDialog d{};
  d.struct_size = sizeof d;
  ZpfMemoryAnswer kept{}, answer{};
  answer.struct_size = sizeof answer;
  a.is("the first request", zpf_memory_request_answer(&q, nullptr, &d, &kept, &answer), ZPF_MEMORY_ASK);
  a.is("its dialog", std::to_string(d.least) + " " + std::to_string(d.most) + " " + std::to_string(d.typed) + " " +
                         std::to_string(d.initial) + " " + std::to_string(d.fits) + " " + std::to_string(d.remember),
       "1 15 1073741824 6 1 1");
  ZpfMemoryChoice choice{sizeof choice, 1, 1, 1, "x"};
  a.is("a limit that is no number",
       zpf_memory_request_answer(&q, &choice, nullptr, &kept, &answer), ZPFM_ERR_INVALID_ARG);
  choice.limit = "8";
  a.is("Skip, 8 GB saved, repeated", zpf_memory_request_answer(&q, &choice, nullptr, &kept, &answer), ZPFM_OK);
  a.is("its answer", std::to_string(answer.action) + " " + std::to_string(answer.limit_gb) + " " +
                         std::to_string(answer.save), "1 8 1");
  a.is("the next request", zpf_memory_request_answer(&q, nullptr, &d, &kept, &answer), ZPFM_OK);
  a.is("its answer, not saved again", std::to_string(answer.action) + " " + std::to_string(answer.save), "1 0");
  row("FM.DLG.MEMORY", "the memory question's limit, range and repeated answer", a.wrong);
}

// ZPF.PASSWORD.RETRY: a 7z that hides its names opens with the right password; a wrong one is said to be wrong and
// not asked again; declined, it is a cancel.
struct Retry {
  std::vector<std::string> answers;
  size_t asked;
  fs::path archive;
  int64_t kind;
};
static int64_t retry_password(void *user, const char **password) {
  Retry &t = *static_cast<Retry *>(user);
  t.kind = zpf_password_question_kind();
  if (t.asked == t.answers.size())
    return t.asked++, ZPF_PASSWORD_DECLINED;
  *password = t.answers[t.asked++].c_str();
  return ZPFM_OK;
}
static int64_t retry_open(void *user, const ZpfmReadCallbacks *read, int64_t *) {
  ZpfmCtx *ctx{};
  ZpfmFolder *folder{};
  int64_t r = zpfm_open(nullptr, &ctx);
  r = r ? r : zpfm_folder_open_with_callbacks(ctx, static_cast<Retry *>(user)->archive.c_str(), read, &folder);
  zpfm_close(ctx);
  return r;
}
static void password_retry() {
  fs::path dir = work / "retry", in = dir / "in";
  input(in);
  Answers a;
  ZpfArchiveProperty hide{"he", ZPF_ARCHIVE_PROP_BOOL, 1, nullptr};
  ZpfArchiveOptions o = archiving("7z");
  o.password = "right", o.properties = &hide, o.property_count = 1;
  Retry t{{}, 0, dir / "hidden.7z", -1};
  std::string made = create(in, t.archive, o, callbacks());
  ZpfmReadCallbacks read{sizeof read, &t, nullptr, retry_password};
  auto run = [&](std::vector<std::string> answers) {
    t.answers = answers, t.asked = 0;
    int64_t prompts = -1, r = zpf_password_run(&read, retry_open, &t, &prompts);
    return std::to_string(r) + " after " + std::to_string(prompts);
  };
  a.is("right", run({"right"}), "0 after 1");
  a.is("the question's kind", t.kind, ZPF_PASSWORD_QUESTION_READ);
  a.is("wrong", run({"wrong", "right"}), std::to_string(ZPFM_ERR_WRONG_PASSWORD) + " after 1");
  a.is("declined", run({}), std::to_string(ZPFM_ERR_ABORTED) + " after 1");
  // Add to the archive asks to change it.
  ZpfmUpdateCallbacks cb = callbacks();
  cb.read = read;
  t.answers = {"right"}, t.asked = 0, t.kind = -1;
  cb.read.user = &t;
  o.replace = ZPF_ARCHIVE_EXISTING_UPDATE;
  o.password = nullptr, o.property_count = 0;
  cb.event = nullptr;
  a.is("adding to it", zpf_archive_run(in.c_str(), t.archive.c_str(), kItems, 1, &o, &cb), ZPFM_OK);
  a.is("that question's kind", t.kind, ZPF_PASSWORD_QUESTION_UPDATE);
  row("ZPF.PASSWORD.RETRY", "a wrong password reported, not asked again", made.empty() ? a.wrong : made);
}

// FM.ADD.RUN: the Add dialog's fields: what each format offers, the archive's name as the format changes, Browse,
// and the engine properties its choices give.
static int gather(void *user, const char *name, int64_t number, const char *text) {
  *static_cast<std::string *>(user) += std::string(name) + "=" + (text ? text : std::to_string(number)) + ";";
  return 0;
}
static int64_t pick(zpf_compress *m, int field, const std::string &choice) { // the choice's index, once chosen
  int64_t count = 0, selected = -1, enabled = 0;
  zpf_compress_field(m, field, &count, &selected, &enabled);
  for (int64_t i = 0; i < count; i++)
    if (str(zpf_compress_choice(m, field, i)) == choice)
      return zpf_compress_select(m, field, i) ? -2 : i;
  return -1;
}
static void add_dialog() {
  Answers a;
  zpf_compress *m{};
  a.is("opening", zpf_compress_open(ZPF_COMPRESS_ABI_VERSION, 8, int64_t(16) << 30, &m), 0);
  zpf_compress_info info{};
  a.is("CPUs", zpf_compress_cpus(m), 8);
  a.is("7z's information", zpf_compress_info_get(m, &info), 0);
  a.is("7z encrypts, and its names", info.caps & (ZPF_C_ENCRYPT | ZPF_C_HEADERS), ZPF_C_ENCRYPT | ZPF_C_HEADERS);
  a.is("the RAM", info.ram_bytes, int64_t(16) << 30);
  a.is("update modes", zpf_compress_update_modes(m), 15);
  a.is("gzip for several items", zpf_compress_set_single_file(m, 0) ? -9 : pick(m, ZPF_C_FORMAT, "gzip"), -1);
  auto name = [&](const char *typed, const char *previous, const char *original) {
    return words([&](char *o, int64_t n) { return zpf_compress_archive_name(m, typed, previous, original, o, n); });
  };
  a.is("7z's name for several items", name("folder", nullptr, nullptr), "folder.7z");
  a.is("one file", zpf_compress_set_single_file(m, 1), 0);
  a.is("7z's name for report.txt", name("report", nullptr, "report.txt"), "report.7z");
  a.is("gzip for one file", pick(m, ZPF_C_FORMAT, "gzip") > 0, 1);
  a.is("gzip's name for report.txt", name("report.7z", "7z", "report.txt"), "report.txt.gz");
  a.is("gzip does not encrypt", zpf_compress_info_get(m, &info) ? -1 : info.caps & ZPF_C_ENCRYPT, 0);
  const int64_t zip = pick(m, ZPF_C_FORMAT, "zip");
  a.is("zip's name after gzip", name("report.txt.gz", "gzip", "report.txt"), "report.zip");
  a.is("gzip's extension", str(zpf_archive_extension("gzip")), "gz");
  a.is("zip's extension", str(zpf_archive_extension("zip")), "zip");
  a.is("rar's extension", str(zpf_archive_extension("rar")), "(none)");
  const int64_t sz = pick(m, ZPF_C_FORMAT, "7z");
  int64_t index = -9, count = 0, initial = -9, formats = 0, selected = 0, enabled = 0;
  a.is("x.ZIP", zpf_compress_format_for_path(m, "/d/x.ZIP", &index), 0);
  a.is("the format of x.ZIP", index, zip);
  zpf_compress_format_for_path(m, "/d/x.7z", &index);
  a.is("the format of x.7z, chosen already", index, -1);
  zpf_compress_format_for_path(m, "/d/x", &index);
  a.is("the format of x", index, -1);
  zpf_compress_field(m, ZPF_C_FORMAT, &formats, &selected, &enabled);
  a.is("Browse's filters", zpf_compress_browse_filters(m, &count, &initial), 0);
  a.is("one a format, one for all, one for all files", count, formats + 2);
  a.is("the first filter", initial, sz);
  auto browse = [&](const char *p, int64_t filter) {
    return words([&](char *o, int64_t n) { return zpf_compress_browse_path(m, p, filter, &index, o, n); });
  };
  a.is("x with zip's filter", browse("/d/x", zip), "/d/x.zip");
  a.is("the format it selects", index, zip);
  a.is("x with all files", browse("/d/x", count - 1), "/d/x");
  a.is("x past the last filter", browse("/d/x", count), std::to_string(ZPFM_ERR_NOT_FOUND).insert(0, "(") + ")");
  auto part = [](const char *p, int64_t i) {
    return words([&](char *o, int64_t n) { return zpf_compress_path_parts(p, i, o, n); });
  };
  a.is("the parts of /d/x.7z", part("/d/x.7z", 0) + " " + part("/d/x.7z", 1), "/d/ x.7z");
  a.is("the parts of x.7z", part("x.7z", 0) + " " + part("x.7z", 1), " x.7z");
  a.is("all files' words", words([&](char *o, int64_t n) {
         return zpf_compress_browse_filter_text(m, count - 1, 0, nullptr, nullptr, o, n);
       }), "All Files (*.*)");
  a.is("a level's words", words([&](char *o, int64_t n) {
         return zpf_compress_choice_text(m, ZPF_C_LEVEL, 0, nullptr, nullptr, o, n);
       }).find("Store") != std::string::npos, 1);
  // The Parameters text, and what is passed for the choices.
  std::string sent, sent_text;
  char diagnostic[256] = "";
  a.is("parameters", zpf_compress_parameters(m, "x=9 -mfoo=a=b bar", gather, &sent, diagnostic, sizeof diagnostic), 0);
  a.is("as passed", sent, "x=9;foo=a=b;bar=;");
  a.is("the same in words", zpf_compress_parameters_text(m, "x=9 -mfoo=a=b bar", gather, &sent_text, diagnostic,
                                                         sizeof diagnostic, nullptr, nullptr), 0);
  a.is("as passed in words", sent_text, sent);
  const std::string over(4097, 'x');
  a.is("over 4096 bytes", zpf_compress_parameters(m, over.c_str(), nullptr, nullptr,
       diagnostic, sizeof diagnostic), -1);
  a.is("its field set", zpf_compress_set_text(m, ZPF_C_TEXT_PARAMETERS, "yx=7"), 0);
  a.is("its field", str(zpf_compress_text(m, ZPF_C_TEXT_PARAMETERS)), "yx=7");
  a.is("level Store", zpf_compress_select(m, ZPF_C_LEVEL, 0), 0);
  sent.clear();
  zpf_compress_properties_text(m, 0, gather, &sent, diagnostic, sizeof diagnostic, nullptr, nullptr);
  a.is("7z's properties at Store hold x=0, then yx=7: " + sent,
       sent.find("x=0;") == 0 && sent.size() > 5 && sent.rfind("yx=7;") == sent.size() - 5, 1);
  pick(m, ZPF_C_FORMAT, "zip");
  a.is("zip with AES-256", pick(m, ZPF_C_CIPHER, "AES-256") > 0, 1);
  sent.clear();
  zpf_compress_properties_text(m, 1, gather, &sent, diagnostic, sizeof diagnostic, nullptr, nullptr);
  a.is("an encrypted zip's properties hold em=AES-256: " + sent, sent.find("em=AES-256;") != sent.npos, 1);
  zpf_compress_close(m);
  fs::path dir = work / "single";
  input(dir);
  const char *file[] = {"a.txt"}, *folder[] = {"sub"}, *gone[] = {"gone"};
  a.is("a.txt is one file", zpf_compress_single_input(dir.c_str(), file, 1), 1);
  a.is("sub is one file", zpf_compress_single_input(dir.c_str(), folder, 1), 0);
  a.is("two items are one file", zpf_compress_single_input(dir.c_str(), kItems, 2), 0);
  a.is("one gone is one file", zpf_compress_single_input(dir.c_str(), gone, 1), 0);
  row("FM.ADD.RUN", "the Add dialog's formats, names, Browse and properties", a.wrong);
}

// FM.ADD.RUN: what OK of the Add dialog refuses and asks, in order; the existing archive's answers.
static void add_checks() {
  fs::path dir = work / "add-checks";
  put(dir / "there.7z", "x");
  Answers a;
  zpf_compress *m{};
  zpf_compress_open(ZPF_COMPRESS_ABI_VERSION, 8, int64_t(16) << 30, &m);
  ZpfCompressStep s{};
  const std::string folder = dir.string();
  const ZpfCompressDraft plain{ZPF_COMPRESS_ABI_VERSION, sizeof plain, folder.c_str(), "new.7z", "", "", 0, 0, "",
                               ZPF_ARCHIVE_MODE_ADD, 0, ZPF_COMPRESS_DIALOG};
  ZpfCompressDraft d = plain;
  auto ok = [&](int64_t from) {
    const int64_t r = zpf_compress_check(m, &d, from, &s);
    return r ? said("zpf_compress_check", r) : std::to_string(s.kind) + " " + std::to_string(s.check);
  };
  auto expect = [&](int64_t kind, int64_t check) { return std::to_string(kind) + " " + std::to_string(check); };
  a.is("a new archive", ok(0), expect(ZPF_COMPRESS_DONE, ZPF_COMPRESS_CHECK_COUNT));
  d.password = "a\0b", d.password_length = 3;
  a.is("a password with a NUL", ok(0), expect(ZPF_COMPRESS_REFUSE, ZPF_COMPRESS_CHECK_PASSWORD_NUL));
  d.password = "ab", d.password_length = 2, d.reenter = "ac", d.reenter_length = 2;
  a.is("two passwords", ok(0), expect(ZPF_COMPRESS_REFUSE, ZPF_COMPRESS_CHECK_PASSWORD_MISMATCH));
  a.is("their words", words([&](char *o, int64_t n) {
         return zpf_compress_check_text(m, &d, s.check, 1, nullptr, nullptr, o, n);
       }), "Passwords do not match");
  zpf_compress_set_flag(m, ZPF_C_FLAG_SHOW_PASSWORD, 1);
  a.is("the same with Show password", ok(0), expect(ZPF_COMPRESS_DONE, ZPF_COMPRESS_CHECK_COUNT));
  d = plain, d.name = "";
  a.is("no name", ok(0), expect(ZPF_COMPRESS_REFUSE, ZPF_COMPRESS_CHECK_PATH));
  d = plain, d.volumes = "x";
  a.is("volumes x", ok(0), expect(ZPF_COMPRESS_REFUSE, ZPF_COMPRESS_CHECK_VOLUMES));
  d.volumes = "10K";
  a.is("volumes of 10K", ok(0), expect(ZPF_COMPRESS_ASK, ZPF_COMPRESS_CHECK_SMALL_VOLUMES));
  a.is("Yes by default, and Cancel", std::to_string(s.yes) + std::to_string(s.cancel), "11");
  a.is("after Yes", ok(s.check + 1), expect(ZPF_COMPRESS_DONE, ZPF_COMPRESS_CHECK_COUNT));
  d = plain, d.name = "there", d.update_mode = ZPF_ARCHIVE_MODE_SYNC;
  a.is("an existing archive with Synchronize", ok(0), expect(ZPF_COMPRESS_ASK, ZPF_COMPRESS_CHECK_SYNC));
  a.is("No by default", s.yes, 0);
  a.is("after Yes to it", ok(s.check + 1), expect(ZPF_COMPRESS_DONE, ZPF_COMPRESS_CHECK_COUNT));
  d.update_mode = ZPF_ARCHIVE_MODE_ADD;
  a.is("an existing archive is updated without asking", ok(0), expect(ZPF_COMPRESS_DONE, ZPF_COMPRESS_CHECK_COUNT));
  d = plain;
  const std::string over(4097, 'x');
  zpf_compress_set_text(m, ZPF_C_TEXT_PARAMETERS, over.c_str());
  a.is("parameters over 4096 bytes", ok(0), expect(ZPF_COMPRESS_REFUSE, ZPF_COMPRESS_CHECK_PARAMETERS));
  zpf_compress_set_text(m, ZPF_C_TEXT_PARAMETERS, "");
  pick(m, ZPF_C_FORMAT, "zip");
  d.password = "\xC3\xA9", d.password_length = 2;
  a.is("a zip password not ASCII", ok(0), expect(ZPF_COMPRESS_REFUSE, ZPF_COMPRESS_CHECK_PASSWORD_ASCII));
  zpf_compress_close(m);
  row("FM.ADD.RUN", "what OK of the Add dialog refuses and asks", a.wrong);
}

// FM.ADD.OPTIONS: what the Options dialog offers for each format, and its choices from the dialog to what Add passes.
static void add_options() {
  Answers a;
#ifdef __linux__
  const int64_t keep = ZPF_ADVANCED_PRESERVE_ATIME;
#else
  const int64_t keep = 0;
#endif
  const int64_t links = ZPF_ADVANCED_SYMLINKS | ZPF_ADVANCED_HARDLINKS,
                m_p = ZPF_ADVANCED_MTIME | ZPF_ADVANCED_PRECISION;
  const int64_t a_c = ZPF_ADVANCED_ATIME | ZPF_ADVANCED_CTIME;
  a.is("7z's controls", zpf_archive_advanced_caps("7z", "", 0), m_p | a_c | keep);
  a.is("zip's", zpf_archive_advanced_caps("zip", "", 0), m_p | a_c | keep);
  a.is("zip's with the Unix precision", zpf_archive_advanced_caps("zip", "", 2), m_p | keep);
  a.is("GNU tar's", zpf_archive_advanced_caps("tar", "GNU", 0), links | m_p | keep);
  a.is("POSIX tar's", zpf_archive_advanced_caps("tar", "POSIX", 0), links | m_p | ZPF_ADVANCED_ATIME | keep);
  a.is("wim's", zpf_archive_advanced_caps("wim", "", 0), links | m_p | a_c | keep);
  a.is("gzip's", zpf_archive_advanced_caps("gzip", "", 0), m_p | keep);
  a.is("7z's precisions", zpf_archive_advanced_precisions("7z", ""), 1 | 2);
  a.is("zip's precisions", zpf_archive_advanced_precisions("zip", ""), 1 | 2 | 4 | 8);
  a.is("tar's precisions", zpf_archive_advanced_precisions("tar", "GNU"), 1 | 2 | 4 | 16);
  a.is("gzip's precisions", zpf_archive_advanced_precisions("gzip", ""), 1 | 4);
  zpf_compress *m{};
  zpf_compress_open(ZPF_COMPRESS_ABI_VERSION, 8, int64_t(16) << 30, &m);
  pick(m, ZPF_C_FORMAT, "zip");
  ZpfCompressOptions o{};
  o.struct_size = sizeof o;
  ZpfCompressOptionsView v{};
  v.struct_size = sizeof v;
  auto summary = [&]() { return words([&](char *t, int64_t n) { return zpf_compress_options_text(m, t, n); }); };
  a.is("the choices", zpf_compress_options(m, &o), 0);
  a.is("the precision at first, the format's own", std::to_string(o.precision_set) +
       std::to_string(o.precision), "0-1");
  a.is("zip's view", zpf_compress_options_view(m, &o, &v), 0);
  auto bit = [](int control) { return int64_t(1) << control; };
  a.is("zip shows links", v.shown & (bit(ZPF_OPT_SYM_LINKS) | bit(ZPF_OPT_HARD_LINKS)), 0);
  a.is("zip lists Windows, Unix, DOS", std::to_string(v.precision_count) + std::to_string(v.precisions[0]) +
                                           std::to_string(v.precisions[1]) + std::to_string(v.precisions[2]), "3012");
  a.is("the list enabled before its box is set", v.enabled & bit(ZPF_OPT_PRECISION), 0);
  a.is("the access time shown", (v.shown & bit(ZPF_OPT_ATIME)) != 0, 1);
  a.is("the summary at first", summary(), "");
  for (auto [control, value] : {std::pair{ZPF_OPT_PRECISION_SET, 1}, {ZPF_OPT_PRECISION, 1}, {ZPF_OPT_MTIME_SET, 1},
                                {ZPF_OPT_MTIME, 0}, {ZPF_OPT_LATEST_SET, 1}, {ZPF_OPT_LATEST, 1}})
    a.is("click " + std::to_string(control), zpf_compress_options_edit(m, &o, control, value), 0);
  zpf_compress_options_view(m, &o, &v);
  a.is("the list once its box is set", (v.enabled & bit(ZPF_OPT_PRECISION)) != 0, 1);
  a.is("the access time with the Unix precision", v.shown & bit(ZPF_OPT_ATIME), 0);
  a.is("OK", zpf_compress_set_options(m, &o), 0);
  a.is("the summary", summary(), "tp1 tm- -stl");
  ZpfArchiveAdvanced x{};
  x.abi_version = 1, x.struct_size = sizeof x;
  int64_t store = -1;
  a.is("what Add passes", zpf_compress_advanced(m, &x, &store), 0);
  a.is("its times", std::to_string(x.mtime) + std::to_string(x.atime) + std::to_string(x.time_precision) +
                        std::to_string(x.latest_archive_time) + std::to_string(store), "20210");
  zpf_compress_options_edit(m, &o, ZPF_OPT_PRECISION_SET, 0);
  a.is("the box cleared gives the format's own", std::to_string(o.precision_set) + std::to_string(o.precision), "0-1");
  pick(m, ZPF_C_FORMAT, "tar");
  zpf_compress_options(m, &o);
  o.sym_links = 1;
  zpf_compress_set_options(m, &o);
  a.is("tar's summary with links stored", summary(), "SL");
  a.is("tar's links", zpf_compress_advanced(m, &x, &store) ? -1 : store, 1);
  a.is("tar's type", words([&](char *t, int64_t n) {
         return zpf_compress_options_info_text(m, nullptr, nullptr, t, n);
       }).rfind("Type: tar:", 0), 0);
  a.is("the DOS precision", words([](char *t, int64_t n) {
         return zpf_compress_precision_text(2, nullptr, nullptr, t, n);
       }), "2 sec : DOS");
  zpf_compress_close(m);
  row("FM.ADD.OPTIONS", "what the Options dialog offers, and what Add passes for it", a.wrong);
}

// FM.EXTRACT.RUN: the Extract dialog's fields: the folder proposed and the folder they name.
static void extract_dialog() {
  fs::path dir = work / "extract-dialog", other = dir / "other";
  fs::create_directories(other);
  input(dir / "in");
  Answers a;
  a.is("packing", pack(dir / "in", dir / "a.zip"), "");
  zpf_extract *m{};
  zpf_extract_info info{};
  a.is("opening", zpf_extract_open(ZPF_EXTRACT_ABI_VERSION, "/d", "name", &m), 0);
  a.is("its version", zpf_extract_info_get(m, &info) ? -1 : info.abi_version, ZPF_EXTRACT_ABI_VERSION);
  a.is("its folder", str(zpf_extract_text(m, ZPF_E_DIRECTORY)), "/d");
  a.is("its name", str(zpf_extract_text(m, ZPF_E_NAME)), "name");
  a.is("a password typed", zpf_extract_set_text(m, ZPF_E_PASSWORD, "p"), 0);
  a.is("the password", str(zpf_extract_text(m, ZPF_E_PASSWORD)), "p");
  zpf_extract_close(m);
  a.is("the path modes", str(zpf_extract_choice(ZPF_E_PATH_MODE, 0)) +
                          ", " + str(zpf_extract_choice(ZPF_E_PATH_MODE, 1)) +
                             ", " + str(zpf_extract_choice(ZPF_E_PATH_MODE, 2)) +
                                ", " + str(zpf_extract_choice(ZPF_E_PATH_MODE, 3)),
       "Full pathnames, No pathnames, Absolute pathnames, (none)");
  a.is("a fifth overwrite mode, no sixth", str(zpf_extract_choice(ZPF_E_OVERWRITE_MODE, 4)) != "(none)" &&
                                               !zpf_extract_choice(ZPF_E_OVERWRITE_MODE, 5), 1);
  auto shown = [](int64_t split) {
    return words([&](char *o, int64_t n) { return zpf_extract_open_text("/d/", "name", split, o, n); });
  };
  a.is("the folder box with a separate folder", shown(1), "/d");
  a.is("without one", shown(0), "/d/name");
  auto proposal = [](const fs::path &p, int64_t view, const char *o2) {
    return words([&](char *o, int64_t n) { return zpf_extract_proposal(p.c_str(), view, o2, o, n); });
  };
  const std::string inside = (dir / "a.zip").string();
  a.is("proposed on disk", proposal(dir, 0, other.c_str()), dir.string());
  a.is("proposed in an archive", proposal(dir / "a.zip/sub", 1, other.c_str()), other.string());
  a.is("with one panel", proposal(dir / "a.zip/sub", 1, nullptr), dir.string());
  a.is("with an archive in the other", proposal(dir / "a.zip/sub", 1, inside.c_str()), dir.string());
  a.is("from a relative path", proposal("d", 0, nullptr), "(-1)");
  auto named = [](const char *folder, const char *name) {
    return words([&](char *o, int64_t n) { return zpf_extract_destination("/b/c", folder, name, o, n); });
  };
  a.is("nothing typed", named(" ", nullptr), "/b/c");
  a.is("../x typed", named(" ../x/ ", " n\t"), "/b/x/n");
  a.is("/y/. typed", named("/y/.", nullptr), "/y");
  a.is("*", named("", "*"), "/b/c/*");
  a.is("the root", named("/", nullptr), "/");
  a.is("Extract to removes a doubled folder", zpf_extract_to_eliminates(), 1);
  setting("Options/ElimDupExtract", ZPFM_SETTING_BOOL, 0);
  a.is("set off, it does not", zpf_extract_to_eliminates(), 0);
  zpfm_settings_delete("Options/ElimDupExtract", 0);
  row("FM.EXTRACT.RUN", "the Extract dialog's fields and the folder they name", a.wrong);
}

// FM.DLG.REPLACE: the replace question: each button's decision, those remembered, and what an operation is told.
static void replace_question() {
  Answers a;
  const zpf_replace_file old{"/d/old.txt", 5, "2020-01-02 03:04:05"}, incoming{"new.txt", 2048, nullptr};
  zpf_replace *m{};
  zpf_replace_info info{};
  int64_t got = -9;
  a.is("opening", zpf_replace_open(ZPF_REPLACE_ABI_VERSION, 1, 1, &m), 0);
  a.is("No by default", zpf_replace_info_get(m, &info) ? -1 : info.default_action, ZPF_R_NO);
  auto begin = [&]() { return zpf_replace_begin(m, &old, &incoming, &got) ? int64_t(-1) : got; };
  auto choose = [&](int64_t action) { return zpf_replace_choose(m, action, &got) ? int64_t(-1) : got; };
  a.is("the first file", begin(), ZPF_R_ASK);
  a.is("the old file's text", str(zpf_replace_file_text(m, 0)),
       "/d/\nold.txt\n5 bytes\nModified: 2020-01-02 03:04:05");
  a.is("a second, the first unanswered", begin(), -1);
  a.is("No", choose(ZPF_R_NO), ZPF_R_SKIP);
  a.is("the decision", zpf_replace_decision(m, &got) ? -1 : got, ZPF_R_SKIP);
  a.is("the next file", zpf_replace_begin_text(m, &old, &incoming, &got, nullptr, nullptr) ? -1 : got, ZPF_R_ASK);
  a.is("Yes", choose(ZPF_R_YES), ZPF_R_REPLACE);
  begin();
  a.is("Auto Rename", choose(ZPF_R_AUTO_RENAME), ZPF_R_RENAME);
  a.is("Auto Rename for the next", begin(), ZPF_R_RENAME);
  zpf_replace_close(m);
  for (auto [action, decision] : {std::pair{ZPF_R_YES_ALL, ZPF_R_REPLACE}, {ZPF_R_NO_ALL, ZPF_R_SKIP},
                                  {ZPF_R_CANCEL, ZPF_R_ABORT}}) {
    zpf_replace_open(ZPF_REPLACE_ABI_VERSION, 1, 0, &m);
    begin();
    a.is(str(zpf_replace_button(action)), choose(action), decision);
    a.is(str(zpf_replace_button(action)) + " for the next", begin(), decision);
    zpf_replace_close(m);
  }
  zpf_replace_open(ZPF_REPLACE_ABI_VERSION, 0, 0, &m);
  begin();
  a.is("Yes to All where it is not offered", choose(ZPF_R_YES_ALL), -1);
  zpf_replace_close(m);
  a.is("the title", str(zpf_replace_title()), "Confirm File Replace");
  a.is("the first line", str(zpf_replace_label(0)), "Destination folder already contains processed file.");
  a.is("a copy told Replace", zpf_replace_answer(ZPF_R_REPLACE, 0), ZPF_TRANSFER_REPLACE_ITEM);
  a.is("a copy told Skip", zpf_replace_answer(ZPF_R_SKIP, 0), ZPF_TRANSFER_SKIP_ITEM);
  a.is("an extraction told Rename", zpf_replace_answer(ZPF_R_RENAME, 1), 3);
  a.is("an extraction told Cancel", zpf_replace_answer(ZPF_R_ABORT, 1), ZPFM_ERR_ABORTED);
  a.is("a question that failed", zpf_replace_answer(ZPFM_ERR_NO_MEM, 0), ZPFM_ERR_NO_MEM);
  auto time = [](int64_t seconds) { return words([&](char *o, int64_t n)
    { return zpf_replace_time(seconds, 1, o, n); }); };
  a.is("a time in UTC", time(1000000000), "2001-09-09 01:46:40Z");
  a.is("a time before 1601", time(-11644473601), "(-1)");
  row("FM.DLG.REPLACE", "the replace question's decisions", a.wrong);
}


// The item of folder called name; -1 when there is none.
static int64_t item(ZpfmFolder *f, const std::string &want) {
  int64_t n = 0;
  zpfm_folder_get_num_items(f, &n);
  for (int64_t i = 0; i < n; i++) {
    char text[1024];
    ZpfmProp name{};
    zpfm_folder_get_item_prop(f, i, ZPFM_ITEM_PROP_NAME, &name, text, sizeof text);
    if (name.kind == ZPFM_KIND_STR && name.v.str && want == name.v.str)
      return i;
  }
  return -1;
}
// Selects names in folder, and only them, as clicks with Ctrl do; the last one is focused.
static void choose_items(ZpfmFolder *f, std::vector<std::string> names) {
  zpfm_folder_sel_apply(f, ZPFM_SEL_OP_SELECT_ALL, ZPFM_FALSE);
  for (auto &want : names)
    if (const int64_t at = item(f, want); at < 0 || zpfm_folder_sel_apply(f, ZPFM_SEL_OP_CTRL_CLICK, at))
      throw std::runtime_error("could not select " + want);
}
// The names of a set of a folder's items (ZPFM_SEL_*), in item order.
static std::string chosen(ZpfmFolder *f, int64_t what) {
  std::string out;
  int64_t n = 0, item = 0;
  zpfm_folder_sel_count(f, what, &n);
  for (int64_t i = 0; i < n && !zpfm_folder_sel_at(f, what, i, &item); i++) {
    char text[1024];
    ZpfmProp name{};
    zpfm_folder_get_item_prop(f, item, ZPFM_ITEM_PROP_NAME, &name, text, sizeof text);
    out += (out.empty() ? "" : ",") + str(name.v.str) + (zpfm_folder_sel_contains(f, what, item) == 1 ? "" : "?");
  }
  return out;
}
// A context with folders open in it, closed together.
struct Panels {
  ZpfmCtx *ctx{};
  Panels() {
    if (int64_t r = zpfm_open(nullptr, &ctx))
      throw std::runtime_error(said("zpfm_open", r));
  }
  ~Panels() { zpfm_close(ctx); }
  ZpfmFolder *open(const fs::path &p) {
    ZpfmFolder *f{};
    if (int64_t r = zpfm_folder_open(ctx, p.c_str(), &f))
      throw std::runtime_error(said("opening " + p.string(), r));
    return f;
  }
};

// FM.EDIT.SELECT_ALL, FM.EDIT.INVERT, FM.EDIT.SELECT_MASK, FM.EDIT.SELECT_BY_TYPE, FM.PANEL.MOUSE: which items are
// selected and operated on after clicks, keys, masks and types.
static void selection() {
  fs::path dir = work / "selection-items";
  for (const char *f : {"a.txt", "b.txt", "c.zip", "none"})
    put(dir / f, "x");
  fs::create_directories(dir / "sub.txt");
  Answers a;
  Panels p;
  ZpfmFolder *f = p.open(dir);
  int64_t focus = -9;
  auto at = [&](int64_t pos) { // the item shown at a position: sub.txt, a.txt, b.txt, c.zip, none
    int64_t i = -1;
    zpfm_folder_get_order(f, pos, &i);
    return i;
  };
  auto after = [&](int64_t op, int64_t arg) {
    const int64_t r = zpfm_folder_sel_apply(f, op, arg);
    return r ? said("zpfm_folder_sel_apply", r) : chosen(f, ZPFM_SEL_MARKED);
  };
  a.is("the focus at first", zpfm_folder_sel_focus(f, &focus) ? -9 : focus, -1);
  a.is("operated on with nothing selected", chosen(f, ZPFM_SEL_OPERATED), "");
  a.is("the same for Copy To", chosen(f, ZPFM_SEL_OPERATED_SMART), "a.txt,b.txt,c.zip,none,sub.txt");
  a.is("a click", after(ZPFM_SEL_OP_CLICK, at(1)), "a.txt");
  zpfm_folder_sel_focus(f, &focus);
  a.is("the focus after it", focus, at(1));
  a.is("Shift and a click", after(ZPFM_SEL_OP_SHIFT_CLICK, at(3)), "a.txt,b.txt,c.zip");
  a.is("Ctrl and a click", after(ZPFM_SEL_OP_CTRL_CLICK, at(2)), "a.txt,c.zip");
  a.is("Invert", after(ZPFM_SEL_OP_INVERT, 0), "b.txt,none,sub.txt");
  a.is("Insert at b.txt", after(ZPFM_SEL_OP_TOGGLE, 0), "c.zip,none,sub.txt");
  a.is("an arrow key", after(ZPFM_SEL_OP_MOVE, at(4)), "none");
  a.is("Shift and an arrow key", after(ZPFM_SEL_OP_SHIFT_MOVE, at(3)), "c.zip,none");
  a.is("Select All", after(ZPFM_SEL_OP_SELECT_ALL, 1), "a.txt,b.txt,c.zip,none,sub.txt");
  a.is("Deselect All", after(ZPFM_SEL_OP_SELECT_ALL, 0), "");
  a.is("an item out of range", zpfm_folder_sel_apply(f, ZPFM_SEL_OP_CLICK, 99), ZPFM_ERR_INVALID_ARG);
  a.is("the mask *.txt", zpfm_folder_sel_mask(f, "*.txt", 1), ZPFM_OK);
  a.is("selects", chosen(f, ZPFM_SEL_MARKED), "a.txt,b.txt,sub.txt");
  zpfm_folder_sel_mask(f, "?.txt", 0);
  a.is("the mask ?.txt deselects", chosen(f, ZPFM_SEL_MARKED), "sub.txt");
  auto type = [&](const char *name) {
    choose_items(f, {name});
    zpf_selection_type_apply(f, 1, 0);
    return chosen(f, ZPFM_SEL_MARKED);
  };
  a.is("the type of a.txt", type("a.txt"), "a.txt,b.txt");
  a.is("the type of none", type("none"), "none");
  a.is("the type of a folder", type("sub.txt"), "sub.txt");
  row("FM.EDIT.SELECT_ALL", "what clicks, keys, masks and types select", a.wrong);
}

// FM.CTX.FILE_MENU: which commands can run on what is selected on disk, in a zip, in a rar and in Volumes, and why
// the others cannot; one at a time, together, and by the registry.
static void command_gates() {
  fs::path dir = work / "gates";
  input(dir / "in");
  Answers a;
  a.is("packing", pack(dir / "in", dir / "z.zip"), "");
  Panels p;
  ZpfmFolder *disk = p.open(dir / "in"), *zip = p.open(dir / "z.zip"), *rar = p.open(sample),
             *volumes = p.open(ZPFM_PATH_VOLUMES);
  auto gate = [](const char *symbol, ZpfmFolder *f, int64_t flags = ZPFM_CMD_WIRED) {
    int64_t reason = -9, detail = -9;
    const int64_t r = zpf_command_gate(symbol, f, flags, &reason, &detail);
    return r ? "(" + std::to_string(r) + ")" : std::to_string(reason) + (detail ? "+" + std::to_string(detail) : "");
  };
  a.is("Rename with nothing selected", gate("IDM_RENAME", disk), "16");
  a.is("Delete with nothing selected", gate("IDM_DELETE", disk), "16");
  a.is("Copy To with nothing selected", gate("IDM_COPY_TO", disk), "0");
  choose_items(disk, {"a.txt"});
  choose_items(zip, {"a.txt"});
  choose_items(rar, {listing(rar).substr(0, listing(rar).find_first_of(" /"))});
  for (const char *s : {"IDM_RENAME", "IDM_DELETE", "IDM_SPLIT", "IDM_COMMENT", "IDM_CREATE_FILE", "IDM_CRC32"})
    a.is(std::string(s) + " for a.txt", gate(s, disk), "0");
  a.is("Delete without a handler", gate("IDM_DELETE", disk, 0), "2");
  a.is("Delete without a folder", gate("IDM_DELETE", nullptr), "3");
  a.is("Alternate streams", gate("IDM_ALT_STREAMS", disk), "8");
  a.is("Diff unconfigured", gate("IDM_DIFF", disk), "9");
  a.is("Paste with no files", gate("IDM_EDIT_PASTE", disk), "20");
  a.is("Paste of files", gate("IDM_EDIT_PASTE", disk, ZPFM_CMD_WIRED | ZPFM_CMD_CLIPBOARD_FILES), "0");
  a.is("a menu", gate("IDM_FILE", disk), "1");
  a.is("an unknown command", gate("IDM_NONE", disk), "(-1)");
  a.is("Delete in a zip", gate("IDM_DELETE", zip), "0");
  a.is("Split in a zip", gate("IDM_SPLIT", zip), "6");
  a.is("Create File in a zip", gate("IDM_CREATE_FILE", zip), "12");
  a.is("Extract in a zip", gate("kMenuCmdID_Toolbar_Extract", zip), "0");
  a.is("Add in a zip", gate("kMenuCmdID_Toolbar_Add", zip) != "0", 1);
  a.is("Delete in a rar", gate("IDM_DELETE", rar), "15+" + std::to_string(ZPF_OPERATION_MUTATION_READ_ONLY));
  a.is("Copy To in Volumes", gate("IDM_COPY_TO", volumes), "11");
  choose_items(disk, {"a.txt", "sub"});
  a.is("Rename for two, one focused", gate("IDM_RENAME", disk), "0");
  a.is("Split for two", gate("IDM_SPLIT", disk), "6");
  const char *symbols[] = {"IDM_RENAME", "IDM_NONE", "IDM_DELETE"};
  const int64_t flags[] = {ZPFM_CMD_WIRED, ZPFM_CMD_WIRED, 0};
  int64_t results[3], reasons[3], details[3];
  a.is("three at once", zpf_command_gates(disk, 3, symbols, flags, results, reasons, details), ZPFM_OK);
  a.is("their answers", std::to_string(results[0]) + std::to_string(reasons[0]) + std::to_string(results[1]) +
                            std::to_string(results[2]) + std::to_string(reasons[2]), "00-102");
  int64_t found = 0;
  for (int64_t i = 0; i < zpfm_command_count(); i++) {
    ZpfmCommand c{};
    int64_t reason = -9;
    if (zpfm_command_get(i, &c) || zpfm_command_state(i, disk, ZPFM_CMD_WIRED, &reason))
      a.is("command " + std::to_string(i), "a failure", "an answer");
    else if (c.symbol == std::string("IDM_RENAME") || c.symbol == std::string("IDM_COPY_TO"))
      found++, a.is(c.symbol + std::string(" by the registry"), std::to_string(c.id) + " " + std::to_string(reason),
                    c.symbol == std::string("IDM_RENAME") ? "545 0" : "546 0");
  }
  a.is("both in the registry", found, 2);
  a.is("past the registry's end", zpfm_command_state(zpfm_command_count(), disk, 1, reasons), ZPFM_ERR_INVALID_ARG);
  row("FM.CTX.FILE_MENU", "which commands can run on what is selected, and why others cannot", a.wrong);
}

// FM.CTX.SYSTEM, FM.PANEL.KEYS: the menus, keys and toolbars every client shows: the 7-Zip entries for a text file, an
// archive and an archive's items; the menu bar's popups close, its commands exist and its hints are the keys' own;
// and a context menu's entry refused once the selection it was opened for changed.
static void menus() {
  fs::path dir = work / "menus";
  put(dir / "a.txt", "a");
  put(dir / "in/b.txt", "b");
  Answers a;
  a.is("packing", pack(dir / "in", dir / "z.zip"), "");
  Panels p;
  ZpfmFolder *disk = p.open(dir), *zip = p.open(dir / "z.zip");
  auto entries = [&](ZpfmFolder *f, int64_t flags, int64_t mode) {
    ZpfSevenZipMenu *menu{};
    int64_t reason = -9;
    if (int64_t r = zpf_sevenzip_menu(f, flags, mode, nullptr, nullptr, &menu, &reason))
      return said("zpf_sevenzip_menu", r);
    std::string s;
    for (int64_t i = 0; i < zpf_sevenzip_menu_count(menu); i++) {
      ZpfSevenZipEntry e{};
      zpf_sevenzip_menu_entry(menu, i, &e);
      s += (s.empty() ? "" : " ") + std::string(e.level ? ">" : "") + std::to_string(e.command) + e.argument +
           (e.outside ? "o" : "");
    }
    zpf_sevenzip_menu_free(menu);
    return s.empty() ? "none, reason " + std::to_string(reason) : s;
  };
  const int64_t all = 0xFFFFFFFF, crc = ZPF_CONTEXT_MENU_CRC | ZPF_CONTEXT_MENU_CRC_CASCADED;
  const std::string hashes = " >12CRC32 >12CRC64 >12XXH64 >12MD5 >12SHA1 >12SHA256 >12SHA384 >12SHA512 >12SHA3-256 "
                             ">12BLAKE2sp >12*";
  a.is("nothing selected", entries(disk, all, ZPF_SEVENZIP_CASCADED), "none, reason 16");
  choose_items(disk, {"a.txt"});
  a.is("a text file", entries(disk, all, ZPF_SEVENZIP_CASCADED),
       "7 8 97z 107z 9zip 10zip 11" + hashes + " >13 >14 >15");
  a.is("a text file with Shift, Test alone", entries(disk, ZPF_CONTEXT_MENU_TEST, ZPF_SEVENZIP_EXTENDED), "6");
  choose_items(disk, {"z.zip"});
  a.is("an archive", entries(disk, all & ~crc, ZPF_SEVENZIP_CASCADED),
       "1 2 >2* >2# >2#:e >27z >2zip >2cab >2rar 3 4 5 6 7 8 97z 107z 9zip 10zip");
  choose_items(zip, {"b.txt"});
  a.is("an archive's item", entries(zip, all, ZPF_SEVENZIP_CASCADED), "3 4 5 6 11" + hashes);
  const char *method{}, *label{};
  a.is("the sixth hash", zpf_hash_method(5, &method, &label) ? "" : str(method) + " " + str(label), "SHA256 SHA-256");
  a.is("past the hashes", zpf_hash_method(11, &method, &label), ZPFM_ERR_NOT_FOUND);
  int64_t bits = 0, bit = 0, n = 0;
  std::string first;
  for (char text[256]; zpf_context_menu_row(n, &bit, nullptr, nullptr, text, sizeof text) > 0; n++)
    bits |= bit, first += n ? "" : text;
  a.is("the 7-Zip page's rows", std::to_string(n) + " " + first + " " + std::to_string(bits),
       "14 Open archive 3221241719");
  // The menu bar, its keys and the other tables.
  std::map<std::string, std::string> keys; // a menu hint's key -> its command
  for (int64_t i = 0; i < zpf_key_layout_count(); i++) {
    ZpfKeyRow k{};
    zpf_key_layout_row(i, &k);
    if (k.flags & ZPF_KEY_ROW_MENU)
      keys[k.key] = k.symbol;
  }
  int64_t open = 0, reason = 0, detail = 0;
  std::string seen = ",", bar;
  auto command = [&](const std::string &symbol, const std::string &hint) {
    seen += symbol + ",";
    if (symbol != "IDCLOSE" && symbol.rfind("ZPF_", 0) &&
        zpf_command_gate(symbol.c_str(), disk, ZPFM_CMD_WIRED, &reason, &detail))
      a.is(symbol + " in the menu", "no command", "a command");
    if (!hint.empty() && hint.rfind("Ctrl+X") && hint.rfind("Ctrl+C") && hint.rfind("Ctrl+V"))
      a.is("the key " + hint, keys[hint], symbol);
  };
  for (int64_t i = 0; i < zpf_menu_layout_count(); i++) {
    ZpfMenuRow m{};
    a.is("menu row " + std::to_string(i), zpf_menu_layout_row(i, &m), ZPFM_OK);
    const std::string kind = str(m.kind);
    if (kind == "popup" && open++ == 0)
      bar += str(m.label) + " ";
    open -= kind == "end";
    if (kind == "item" && str(m.symbol) != "IDM_VIEW_TIME")
      command(m.symbol, m.hint);
  }
  a.is("popups left open", open, 0);
  a.is("the menu bar", bar, "&File &Edit &View F&avorites &Tools &Help ");
  std::string own;
  for (int64_t i = 0; i < zpf_menu_own_count(); i++) {
    ZpfMenuOwnRow m{};
    zpf_menu_own_row(i, &m);
    if (str(m.kind) == "item") {
      a.is("the place of " + str(m.symbol), seen.find("," + str(m.place) + ",") != seen.npos, 1);
      command(m.symbol, m.hint);
    } else if (str(m.kind) == "sort")
      own += std::to_string(m.id) + " ";
  }
  a.is("the View menu's sorts", own, "4 5 12 7 0 ");
  ZpfMenuRow past{};
  a.is("past the menu", zpf_menu_layout_row(zpf_menu_layout_count(), &past) != ZPFM_OK, 1);
  std::string context, tree;
  for (int64_t i = 0; i < zpf_context_layout_count(); i++) {
    ZpfContextRow c{};
    zpf_context_layout_row(i, &c);
    context += i ? "" : str(c.kind);
    if (c.tree)
      tree += str(c.kind) + " ";
    a.is("Exit in the context menu", str(c.symbol) == "IDCLOSE", 0);
  }
  a.is("the context menu starts with", context, "sevenzip");
  a.is("and ends in Tree view with", tree, "separator item item ");
  std::string bars;
  for (int64_t i = 0; i < zpf_toolbar_layout_count(); i++) {
    ZpfToolbarRow t{};
    zpf_toolbar_layout_row(i, &t);
    bars += std::to_string(t.toolbar) + str(t.words) + " ";
  }
  a.is("the toolbars", bars, "0Add 0Extract 0Test 1Copy 1Move 1Delete 1Info ");
  row("FM.PANEL.KEYS", "the menus, keys and toolbars agree, and the 7-Zip entries offered", a.wrong);
  Answers b;
  ZpfContextSource *source{};
  choose_items(disk, {"a.txt"});
  b.is("the menu opened", zpf_context_source(disk, nullptr, 0, &source), ZPFM_OK);
  b.is("an entry chosen", zpf_context_source_check(source, disk), ZPFM_OK);
  choose_items(disk, {"z.zip"});
  b.is("chosen after the selection changed", zpf_context_source_check(source, disk), ZPFM_ERR_CHANGED);
  choose_items(zip, {"b.txt"});
  b.is("chosen in another folder", zpf_context_source_check(source, zip), ZPFM_ERR_CHANGED);
  b.is("chosen with no folder", zpf_context_source_check(source, nullptr), ZPFM_ERR_CHANGED);
  zpf_context_source_free(source);
  const char *named[] = {"z.zip"};
  zpf_context_source(disk, named, 1, &source);
  b.is("a desktop's items, once selected", zpf_context_source_check(source, disk), ZPFM_OK);
  zpf_context_source_free(source);
  row("FM.CTX.FILE_MENU", "a context menu's entry once the selection changed", b.wrong);
}

// The steps of a command's plan when they end as answers says (a result, and a dialog's text), up to the last answer:
// each its kind, what it names, "+" and its flags, then in brackets its panel if not 0, its path and its name; "~" is
// root, "\n" a line's end.
using Replies = std::vector<std::pair<int64_t, const char *>>;
static std::string steps(ZpfCommandPlan *plan, ZpfPlanStep s, int64_t r, const Replies &answers, const fs::path &root,
                         std::vector<std::string> *texts) {
  static const char *kinds[] = {"done", "ask", "dialog", "run", "list", "marks"};
  std::string out;
  for (size_t i = 0;; i++) {
    if (r)
      out += " " + said("the plan", r);
    if (r || s.kind < 0 || s.kind > 5)
      break;
    std::string where = str(s.path) + "|" + str(s.name);
    for (size_t at; (at = where.find(root.string())) != where.npos;)
      where.replace(at, root.string().size(), "~");
    for (size_t at; (at = where.find('\n')) != where.npos;)
      where.replace(at, 1, "\\n");
    out += (out.empty() ? "" : " ") + std::string(kinds[s.kind]) + (s.what ? std::to_string(s.what) : "") +
           (s.flags ? "+" + std::to_string(s.flags) : "") + (s.panel ? "@" + std::to_string(s.panel) : "") +
           (where == "|" ? "" : "[" + where + "]");
    if (texts)
      texts->push_back(str(s.title) + "|" + str(s.text));
    if (s.kind == ZPF_PLAN_DONE || i == answers.size())
      break;
    r = zpf_command_plan_next(plan, answers[i].first, answers[i].second, nullptr, nullptr, &s);
  }
  zpf_command_plan_free(plan);
  return out;
}
static std::string plan(const char *symbol, const ZpfPlanInput &in, const Replies &answers, const fs::path &root,
                        std::vector<std::string> *texts = nullptr) {
  ZpfCommandPlan *p{};
  ZpfPlanStep s{};
  const int64_t r = zpf_command_plan(symbol, &in, nullptr, nullptr, &p, &s);
  return steps(p, s, r, answers, root, texts);
}

// The steps of the commands that make or change files in a panel's folder, in the order the core gives them, for a
// panel with a.txt selected on disk, one with a.txt selected in a zip, and the answers a user gives.
static void plans() {
  fs::path dir = work / "plans", in = dir / "in", other = dir / "other", z = dir / "z.zip";
  input(in);
  put(in / "x.001", "one");
  put(in / "x.002", "two");
  fs::create_directories(other);
  Answers a, b, c;
  const std::string made = pack(in, z);
  Panels p;
  ZpfmFolder *disk = p.open(in), *second = p.open(other), *zip = p.open(z), *outer = p.open(dir);
  choose_items(disk, {"a.txt"});
  choose_items(zip, {"a.txt"});
  choose_items(outer, {"z.zip"});
  const ZpfPlanInput on_disk{0, disk, nullptr, 0, nullptr, zpfm_settings_get, 0, nullptr, 0};
  ZpfPlanInput two = on_disk, in_zip = on_disk, archive = on_disk;
  two.other = second, in_zip.folder = zip, archive.folder = outer;
  const int64_t yes = ZPF_PLAN_YES, no = ZPF_PLAN_NO, cancel = ZPF_PLAN_CANCEL;
  std::vector<std::string> said_there;
  // Delete, Rename, Create, Comment, Link, Split and Combine.
  a.is("Shift+Delete, Yes", plan("ZPF_PERMANENT_DELETE", on_disk, {{yes, nullptr}, {0, nullptr}, {0, nullptr}}, dir),
       "ask2+2[~/in\\n\\na.txt|] run2[~/in|] list done");
  a.is("Delete, No", plan("IDM_DELETE", on_disk, {{no, nullptr}}, dir), "ask2+6[~/in\\n\\na.txt|] done");
  a.is("Delete in a zip, cancelled",
       plan("IDM_DELETE", in_zip, {{yes, nullptr}, {ZPFM_ERR_ABORTED, nullptr}}, dir),
       "ask2+2[~/z.zip\\n\\na.txt|] run3[~/z.zip|] done");
  a.is("Rename", plan("IDM_RENAME", on_disk, {{0, "b.txt"}, {0, nullptr}, {0, nullptr}}, dir, &said_there),
       "dialog1[~/in|a.txt] run2[~/in|a.txt] list[|b.txt] done");
  a.is("Rename's box and its new name", said_there[0] + ", " + said_there[1], "Rename|Name:, |b.txt");
  a.is("Rename in a zip to a:b", plan("IDM_RENAME", in_zip, {{0, "a:b"}, {0, nullptr}}, dir),
       "dialog1[~/z.zip|a.txt] ask done");
  a.is("Create Folder", plan("IDM_CREATE_FOLDER", on_disk, {{0, "n/m"}, {0, nullptr}, {0, nullptr}}, dir),
       "dialog1[~/in|New Folder] run2+2[~/in|n/m] list+1[|n] done");
  a.is("Create File, failed", plan("IDM_CREATE_FILE", on_disk, {{0, "a.txt"}, {ZPFM_ERR_EXISTS, nullptr}}, dir),
       "dialog1[~/in|New File] run2+3[~/in|a.txt] done");
  said_there.clear();
  a.is("Create File in a zip", plan("IDM_CREATE_FILE", in_zip, {{0, nullptr}}, dir, &said_there), "ask done");
  a.is("why not", said_there[0], "7zpfm|Error Creating File\nOperation is not supported.");
  a.is("Comment on disk", plan("IDM_COMMENT", on_disk, {{0, "note"}, {0, nullptr}, {0, nullptr}}, dir),
       "dialog2[~/in|] run3[~/in|a.txt] list done");
  a.is("Comment in a zip", plan("IDM_COMMENT", in_zip, {{0, "old"}, {0, "new"}, {0, nullptr}, {0, nullptr}}, dir),
       "run1[~/z.zip|a.txt] dialog2+1[~/z.zip|old] run4[~/z.zip|a.txt] list done");
  a.is("Link, refused once", plan("IDM_LINK", two, {{0, "l"}, {ZPFM_ERR_EXISTS, nullptr}, {0, nullptr}, {0, "m"},
                                                    {0, nullptr}, {0, nullptr}}, dir),
       "dialog1[~/in|~/in/a.txt] run2[~/in|l] ask dialog1[~/in|~/in/a.txt] run2[~/in|m] list done");
  a.is("Split, a wrong size first",
       plan("IDM_SPLIT", two, {{0, ""}, {0, "x"}, {0, nullptr}, {0, ""}, {0, " 2b "}, {0, nullptr}, {0, nullptr}}, dir),
       "dialog1+1[~/other/|~/in/a.txt] dialog2+1 ask+1 dialog1+1[~/other/|~/in/a.txt] dialog2+1 "
       "run3+1[~/other|~/in/a.txt] list done");
  choose_items(disk, {"x.001"});
  a.is("Combine", plan("IDM_COMBINE", two, {{0, ""}, {0, nullptr}, {0, nullptr}}, dir),
       "dialog1[~/other/|~/in/x.001] run3[~/other|~/in/x.001] list done");
  choose_items(disk, {"a.txt"});
  a.is("Combine of a.txt", plan("IDM_COMBINE", two, {{0, nullptr}}, dir), "ask done");
  row("FM.FILE.RENAME", "the steps of Delete, Rename, Create, Comment, Link, Split and Combine",
      made.empty() ? a.wrong : made);
  // Extract, SHA-256, Add, Copy To and Move To.
  b.is("Extract", plan("kExtract", archive, {{0, "/x"}, {0, nullptr}, {0, nullptr}}, dir),
       "dialog1[~|z] run2[/x|] list done");
  b.is("Extract, cancelled", plan("kExtract", archive, {{cancel, nullptr}}, dir), "dialog1[~|z] done");
  b.is("Extract Here", plan("kExtractHere", archive, {{0, nullptr}, {0, nullptr}}, dir), "run2[~|] list done");
  b.is("Extract to", plan("kExtractTo", archive, {{0, nullptr}, {0, nullptr}}, dir), "run2+1[~|z] list done");
  b.is("SHA-256", plan("kHash_Generate_SHA256", on_disk, {{0, nullptr}, {0, nullptr}}, dir),
       "run1+1[~/in/a.txt.sha256|] list done");
  b.is("Add", plan("kMenuCmdID_Toolbar_Add", on_disk, {{0, "/y.zip"}, {0, nullptr}, {0, nullptr}}, dir),
       "dialog1+1[~/in/a.7z|a.txt] run4[/y.zip|~/in] list done");
  b.is("Add to a.zip", plan("kCompressToZip", on_disk, {{0, nullptr}, {0, nullptr}, {0, nullptr}}, dir),
       "dialog2+1[~/in|a.zip] run4[~/in/a.zip|~/in] list done");
  b.is("Compress to a.7z and email",
       plan("kCompressTo7zEmail", on_disk, {{0, nullptr}, {0, "/mail"}, {0, nullptr}, {0, nullptr}, {0, nullptr}}, dir),
       "dialog2+3[~/in|a.7z] run3[|a.7z] run4+2[/mail/a.7z|~/in] run5+1[/mail/a.7z|] list done");
  b.is("Copy To", plan("IDM_COPY_TO", two, {{0, "/t"}, {0, nullptr}, {0, nullptr}, {0, nullptr}}, dir),
       "dialog1[~/other/|~/other] run2[/t|] list@1 marks done");
  b.is("Move To", plan("IDM_MOVE_TO", two, {{0, "/t"}, {0, nullptr}, {0, nullptr}, {0, nullptr}, {0, nullptr}}, dir),
       "dialog1+1[~/other/|~/other] run2+1[/t|] list list@1 marks done");
  b.is("Copy to Same", plan("ZPF_COPY_SAME", two, {{0, "/t"}, {0, nullptr}, {0, nullptr}}, dir),
       "dialog1+2[a.txt|~/other] run2[/t|] list done");
  b.is("Move out of a zip, No", plan("IDM_MOVE_TO", in_zip, {{0, "/t"}, {no, nullptr}}, dir),
       "dialog1+1[~/|] ask1+2[a.txt|] done");
  row("FM.ADD.RUN", "the steps of Extract, SHA-256, Add, Copy To and Move To", made.empty() ? b.wrong : made);
  // The clipboard, a drop, a drag's end and an external program's end.
  c.is("Copy of files", plan("IDM_EDIT_COPY", on_disk, {{0, nullptr}}, dir), "run3[~/in|] done");
  c.is("Cut of files", plan("IDM_EDIT_CUT", on_disk, {{0, nullptr}}, dir), "run3+3[~/in|] done");
  c.is("Copy in a zip, the clipboard replaced meanwhile",
       plan("IDM_EDIT_COPY", in_zip, {{0, "/e"}, {0, nullptr}, {ZPF_CLIPBOARD_PLAN_REPLACED, nullptr}, {0, nullptr},
                                      {0, nullptr}}, dir),
       "run1 run2[~/z.zip|/e] run3[~/z.zip|/e] ask run4[/e|] done");
  const char *names[] = {"q.txt"};
  const std::string from = (in / "a.txt").string();
  const char *paths[] = {from.c_str()};
  ZpfPlanInput paste{0, second, nullptr, ZPF_PASTE_PLAN_OWN | ZPF_PASTE_PLAN_MOVE, nullptr, nullptr, 0, names, 1};
  c.is("Paste of a cut", plan("IDM_EDIT_PASTE", paste, {{0, nullptr}, {0, nullptr}, {0, nullptr}, {0, nullptr}}, dir),
       "run1 run2+3[~/other|] list run3 done");
  c.is("Paste of a cut in a zip",
       plan("IDM_EDIT_PASTE", paste, {{0, z.c_str()}, {yes, nullptr}, {0, nullptr}, {0, nullptr}, {0, nullptr}}, dir),
       "run1 ask1+1[q.txt|] run1 run2+3[~/other|] list run3");
  c.is("Paste of a cut already pasted", plan("IDM_EDIT_PASTE", paste, {{ZPFM_ERR_CHANGED, nullptr}, {0, nullptr}}, dir),
       "run1 ask done");
  paste.flags = 0, paste.items = paths;
  c.is("Paste of another program's file", plan("IDM_EDIT_PASTE", paste, {{0, nullptr}, {0, nullptr}}, dir),
       "run2[~/other|] list done");
  ZpfPlanInput drop{0, second, nullptr, 0, other.c_str(), nullptr, 0, paths, 1};
  c.is("a drop that copies", plan("ZPF_DROP", drop, {{0, nullptr}, {0, nullptr}, {0, nullptr}}, dir),
       "run7[~/other|] list run1 done");
  drop.result = ZPF_DROP_MOVE;
  c.is("a drop that moves", plan("ZPF_DROP", drop, {{0, nullptr}, {0, nullptr}, {0, nullptr}}, dir),
       "run7+2[~/other|] list run1+1 done");
  drop.result = ZPF_DROP_ADD;
  c.is("a drop that adds", plan("ZPF_DROP", drop, {{0, nullptr}, {0, nullptr}}, dir), "run1 run5[~/other|] done");
  drop.folder = zip, drop.argument = z.c_str(), drop.result = ZPF_DROP_CONFIRM;
  c.is("a drop on a zip, No", plan("ZPF_DROP", drop, {{no, nullptr}}, dir), "ask2 done");
  ZpfPlanInput end{1, nullptr, nullptr, ZPF_DRAG_END_DROPPED | ZPF_DRAG_END_CLEAN | ZPF_DRAG_END_SAME, nullptr, nullptr,
                   0, nullptr, 0};
  c.is("a drag's end", plan("ZPF_DRAG_END", end, {{0, nullptr}}, dir), "marks@1 done");
  end.flags |= ZPF_DRAG_END_LISTED;
  c.is("a drag's end with messages", plan("ZPF_DRAG_END", end, {}, dir), "done");
  const char *copy[] = {"m.txt", "/r/m.txt"};
  ZpfPlanInput ended{0, nullptr, nullptr, 0, z.c_str(), zpfm_settings_get, 5000, copy, 2};
  setting("FM/ShowExternalFileNotice", ZPFM_SETTING_BOOL, 1);
  c.is("an edited copy, Yes",
       plan("ZPF_EXTERNAL", ended, {{0, nullptr}, {ZPF_EXTERNAL_CHANGED, nullptr},
                                   {ZPF_OPERATION_MUTATION_WRITABLE, nullptr},
                                    {yes, nullptr}, {0, nullptr}, {0, nullptr}, {0, nullptr}}, dir),
       "dialog1+1[|Finished Using File] run2[/r/m.txt|m.txt] run3[/r/m.txt|m.txt] ask2 run4[/r/m.txt|m.txt] list "
       "run5[/r/m.txt|m.txt] done");
  c.is("Keep Recovery", plan("ZPF_EXTERNAL", ended, {{cancel, nullptr}}, dir), "dialog1+1[|Finished Using File] done");
  setting("FM/ShowExternalFileNotice", ZPFM_SETTING_BOOL, 0);
  c.is("the notice hidden, unchanged",
       plan("ZPF_EXTERNAL", ended, {{ZPF_EXTERNAL_UNCHANGED, nullptr}, {0, nullptr}}, dir),
       "run2[/r/m.txt|m.txt] run5[/r/m.txt|m.txt] done");
  zpfm_settings_delete("FM/ShowExternalFileNotice", 0);
  c.is("an unknown command's plan", plan("IDM_NONE", on_disk, {}, dir), " " + said("the plan", ZPFM_ERR_INVALID_ARG));
  row("FM.EDIT.CLIPBOARD", "the steps of Copy, Cut, Paste, a drop, a drag's end and an external edit",
      made.empty() ? c.wrong : made);
}

// FM.START.PATH, FM.START.RESTORE, ZPF.START.SAVED_FOLDER_FALLBACK: the steps of a start: the panels opened, a saved
// folder that is gone, and a start path that does not open.
static void start_plan() {
  fs::path dir = work / "start";
  fs::create_directories(dir / "saved");
  Answers a;
  zpf_panel_path_save(zpfm_settings_set, 0, (dir / "saved").c_str());
  zpf_panel_path_save(zpfm_settings_set, 1, (dir / "saved").c_str());
  ZpfPlanInput in{0, nullptr, nullptr, ZPF_START_TWO_PANELS, dir.c_str(), zpfm_settings_get, 0, nullptr, 0};
  a.is("a folder given, two panels", plan("ZPF_START", in, {{0, nullptr}, {0, nullptr}, {0, nullptr}}, dir),
       "run1+1[~|] run1@1[~/saved|] run3 done");
  in.flags = 0, in.argument = nullptr;
  a.is("nothing given, one panel", plan("ZPF_START", in, {{0, nullptr}, {0, nullptr}, {0, nullptr}}, dir),
       "run1[~/saved|] run1+4@1[~/saved|] run3 done");
  a.is("a saved folder that does not open",
       plan("ZPF_START", in, {{ZPFM_ERR_ACCESS, "denied"}, {0, nullptr}, {0, nullptr}, {0, nullptr},
                        {0, nullptr}}, dir),
       "run1[~/saved|] run1[zpfm:volumes|] run1+4@1[~/saved|] run3 run2 done");
  in.argument = dir.c_str();
  a.is("a start path that does not open", plan("ZPF_START", in, {{ZPFM_ERR_NO_FORMAT, "why"}, {0, nullptr}}, dir),
       "run1+1[~|] ask done+1");
  row("FM.START.PATH", "the steps of a start", a.wrong);
}

// FM.FILE.OPEN_INSIDE_ONE, FM.FILE.COMMENT, ZPF.EDIT.READONLY_REASON: an archive opened as a type, an item's comment,
// what each archive's view lets change and why not, and the comments an item can take.
static void archive_views() {
  fs::path dir = work / "archive-views", in = dir / "in", z = dir / "z.zip";
  input(in);
  fs::create_directories(dir / "one");
  put(dir / "one/a.txt", "hello");
  std::string made = pack(in, z);
  ZpfmUpdateCallbacks cb = callbacks();
  const char *one[] = {"a.txt"};
  for (const char *f : {"7z", "gzip", "xz"}) {
    const ZpfArchiveOptions o = archiving(f);
    if (int64_t r = zpf_archive_run((dir / "one").c_str(), (dir / f).c_str(), one, 1, &o, &cb); r && made.empty())
      made = said(std::string("making a ") + f, r);
  }
  Answers a;
  Panels p;
  auto as = [&](const fs::path &path, const char *type) {
    ZpfmFolder *f{};
    const int64_t r = zpf_open_format(p.ctx, path.c_str(), type, nullptr, &f);
    return r ? std::to_string(r) : listing(f);
  };
  const std::string all = "sub/, a.txt 5";
  a.is("a zip opened as a zip", as(z, "zip"), all);
  a.is("a zip opened as *", as(z, "*"), all);
  a.is("a zip opened as a 7z", as(z, "7z"), std::to_string(ZPFM_ERR_NO_FORMAT));
  View v;
  auto state = [&](const fs::path &path) {
    int64_t caps = -1, reason = -1;
    if (std::string e = v.open(path); !e.empty())
      return e;
    const int64_t r = zpf_archive_write_state(v.folder, &caps, &reason);
    return r ? std::to_string(r) : std::to_string(caps) + " " + std::to_string(reason);
  };
  a.is("what a 7z lets change", state(dir / "7z"), "47 0"); // all but a comment
  a.is("what an xz does", state(dir / "xz"), "4 6");        // writing its item back
  a.is("what a gzip does", state(dir / "gzip"), "6 6");     // that and its name
  a.is("what a rar does", state(sample), "0 2");
  a.is("what a zip does", state(z), "63 0");
  int64_t caps, reason;
  a.is("asked of a folder on disk", zpf_archive_write_state(p.open(in), &caps, &reason), ZPFM_ERR_NOT_SUPPORTED);
  if (int64_t r = zpf_operation_mutation_comment(v.id, "a.txt", "n\xC3\xB6te", &cb))
    a.wrong += said("zpf_operation_mutation_comment", r);
  a.is("asked of a zip changed since", zpf_archive_write_state(v.folder, &caps, &reason), ZPFM_ERR_CHANGED);
  v.open(z);
  const int64_t at = item(v.folder, "a.txt");
  a.is("the comment", words([&](char *o, int64_t n) { return zpf_archive_get_comment(v.folder, at, o, n); }),
       "n\xC3\xB6te");
  a.is("its length", zpf_archive_get_comment(v.folder, at, nullptr, 0), 5);
  a.is("the length of none", zpf_archive_get_comment(v.folder, item(v.folder, "sub"), nullptr, 0), 0);
  const std::string longest(65535, 'c'), longer = longest + "c";
  a.is("the longest comment", zpf_operation_comment_check(longest.data(), 65535), ZPFM_OK);
  a.is("one byte more", zpf_operation_comment_check(longer.data(), 65536), ZPFM_ERR_INVALID_ARG);
  a.is("an empty comment", zpf_operation_comment_check("", 0), ZPFM_OK);
  a.is("a comment not in UTF-8", zpf_operation_comment_check("a\xFF", 2), ZPFM_ERR_INVALID_ARG);
  a.is("a comment with a NUL", zpf_operation_comment_check("a\0b", 3), ZPFM_ERR_INVALID_ARG);
  row("ZPF.EDIT.READONLY_REASON", "what each archive lets change, a type to open it as, and a comment",
      made.empty() ? a.wrong : made);
}

// FM.VIEW.FLAT, FM.VIEW.REFRESH: an archive's view: what it names, its folders and Flat View, and that a change to the
// archive is seen; and a checksum file tested as chosen in a panel.
static void archive_identity() {
  fs::path dir = work / "identity", in = dir / "in", z = dir / "z.zip";
  input(in);
  Answers a;
  View v;
  const std::string made = pack(in, z);
  if (std::string e = made.empty() ? v.open(z) : made; !e.empty())
    return row("FM.VIEW.FLAT", "an archive's views", e);
  auto field = [](const ZpfOperationIdentity *id, int64_t what) {
    const char *s = nullptr;
    const int64_t r = zpf_operation_identity_get(id, what, &s);
    return r ? std::to_string(r) : str(s);
  };
  a.is("its file", field(v.id, ZPF_OPERATION_IDENTITY_PHYSICAL), z.string());
  a.is("its folder", field(v.id, ZPF_OPERATION_IDENTITY_DIRECTORY), "");
  a.is("its type, opened by itself", field(v.id, ZPF_OPERATION_IDENTITY_FORMAT), "");
  a.is("its member, not nested", field(v.id, ZPF_OPERATION_IDENTITY_MEMBER), "");
  auto view = [&](const char *folder, int64_t flat) {
    ZpfmFolder *f{};
    const int64_t r = zpf_operation_identity_view(v.id, v.ctx, folder, flat, nullptr, &f);
    return r ? std::to_string(r) : listing(f, false);
  };
  a.is("the folder sub", view("sub", 0), "b.bin 300000, \xC3\xA9t\xC3\xA9.txt 6");
  a.is("Flat View", view("", 1), "a.txt 5, sub/b.bin 300000, sub/\xC3\xA9t\xC3\xA9.txt 6");
  a.is("the folder ..", view("..", 0), std::to_string(ZPFM_ERR_INVALID_ARG));
  ZpfOperationIdentity *parent{};
  a.is("the level above one not nested", zpf_operation_identity_parent(v.id, &parent), ZPFM_ERR_NOT_FOUND);
  a.is("whether it changed", zpf_operation_identity_check(v.id), ZPFM_OK);
  put(z, read(z) + "more");
  a.is("whether it changed, once written to", zpf_operation_identity_check(v.id), ZPFM_ERR_CHANGED);
  row("FM.VIEW.FLAT", "an archive's views, and that a change is seen", a.wrong);
  Answers b;
  const char *sums[] = {"in.sha256", "in.sha256"};
  std::string report;
  auto keep = [](void *to, const char *text) { *(std::string *)to += text; };
  ZpfmUpdateCallbacks cb = callbacks();
  zpf_checksum_generate(in.c_str(), kItems, 2, (in / "in.sha256").c_str(), 0, &cb.read, nullptr, ignore);
  b.is("a checksum file tested", zpf_checksum_test_text(in.c_str(), sums, 1, &cb, &report, keep, nullptr, nullptr),
       ZPFM_OK);
  b.is("its report says there are no errors", report.find("There are no errors") != report.npos, 1);
  b.is("one chosen in a folder",
       zpf_checksum_test_direct_text(in.c_str(), sums, 1, &cb, &report, keep, nullptr, nullptr),
       ZPFM_OK);
  b.is("one named twice is refused",
       zpf_checksum_test_direct_text(in.c_str(), sums, 2, &cb, &report, keep, nullptr, nullptr) < 0, 1);
  put(in / "a.txt", "jello");
  b.is("tested once a.txt changed",
       zpf_checksum_test_text(in.c_str(), sums, 1, &cb, &report, keep, nullptr, nullptr), ZPFM_ERR_CRC);
  b.is("one chosen then",
       zpf_checksum_test_direct_text(in.c_str(), sums, 1, &cb, &report, keep, nullptr, nullptr), ZPFM_ERR_CRC);
  row("FM.CTX.HASH_TEST", "a checksum file's test, its report and a file changed", b.wrong);
}

// FM.FILE.OPEN, ZPF.SAFETY.OPEN_ASK, FM.DLG.VIRUS_NAME: what Open, View and Edit do with an item, and after an archive
// did not open; which files on disk are asked about; and a name as a question shows it.
static void open_decisions() {
  fs::path dir = work / "open-decisions";
  put(dir / "plain", "x");
  put(dir / "run", "x");
  fs::permissions(dir / "run", fs::perms::owner_all);
  fs::create_symlink("run", dir / "to-run");
  fs::create_symlink("gone", dir / "to-gone");
  Answers a;
  auto path = [&](const char *name, const char *at) {
    int64_t reasons = -1;
    const int64_t r = zpf_open_safety_path(name, ZPF_OPEN_PURPOSE_DESKTOP, at ? (dir / at).c_str() : nullptr, 0,
                                           &reasons);
    return std::to_string(r) + " " + std::to_string(reasons);
  };
  a.is("a document", path("plain", "plain"), "0 0");
  a.is("an executable file", path("run", "run"), "1 32");
  a.is("a link to one", path("to-run", "to-run"), "1 32");
  a.is("a link to nothing", path("to-gone", "to-gone"), "0 0");
  a.is("a script's name alone", path("a.sh", nullptr), "1 16");
  a.is("a name with five spaces", path("a.txt     .sh", nullptr).substr(0, 1), "2");
  auto shown = [](const char *name) {
    return words([&](char *o, int64_t n) { return zpf_open_safety_escape(name, o, n); });
  };
  a.is("a name as shown", shown("a b\\c"), "a b\\\\c");
  a.is("one with a tab and a turn of direction", shown("a\tb\xE2\x80\xAE"), "a\\u{0009}b\\u{202E}");
  a.is("one with 40 spaces", shown(("a" + std::string(40, ' ') + "b").c_str()), "a\\u{0020}\xC3\x97" "40b");
  a.is("one not in UTF-8", shown("a\xFF"), "a\\x{FF}");
  a.is("20 items opened at once", zpf_open_selection_allowed(20), 1);
  a.is("21 items", zpf_open_selection_allowed(21), 0);
  const struct { const char *what; int64_t mode, folder, count, want; } plans[] = {
      {"Open, a file", ZPFM_OPEN_DEFAULT, 0, 1, 7},          {"Open, a folder", ZPFM_OPEN_DEFAULT, 1, 1, 2},
      {"Open, a file of several", ZPFM_OPEN_DEFAULT, 0, 3, 5},
      {"Open, a folder of several", ZPFM_OPEN_DEFAULT, 1, 3, 10},
      {"Open, .. selected", ZPFM_OPEN_DEFAULT, 3, 1, 16},    {"Open Inside, a file", ZPFM_OPEN_INSIDE, 0, 1, 2},
      {"Open Inside, ..", ZPFM_OPEN_INSIDE, 2, 1, 16},       {"Open Outside, a file", ZPFM_OPEN_OUTSIDE, 0, 1, 5},
      {"View, a file", ZPFM_OPEN_VIEW, 0, 1, 37},            {"Edit, a file", ZPFM_OPEN_EDIT, 0, 1, 5},
      {"Edit, a folder", ZPFM_OPEN_EDIT, 1, 1, 0},           {"Edit, ..", ZPFM_OPEN_EDIT, 2, 1, 0}};
  for (auto &p : plans)
    a.is(p.what, zpf_open_plan("a.zip", p.mode, p.folder, p.count), p.want);
  a.is("Open, a document 7zFM always hands over", zpf_open_plan("a.txt", ZPFM_OPEN_DEFAULT, 0, 1), 5);
  a.is("Open, not an archive", zpf_open_next(7, ZPFM_OPEN_DEFAULT, ZPFM_ERR_NO_FORMAT), ZPF_OPEN_NEXT_EXTERNAL);
  a.is("Open, cancelled", zpf_open_next(7, ZPFM_OPEN_DEFAULT, ZPFM_ERR_ABORTED), ZPF_OPEN_NEXT_SILENT);
  a.is("Open, a wrong password", zpf_open_next(7, ZPFM_OPEN_DEFAULT, ZPFM_ERR_WRONG_PASSWORD),
       ZPF_OPEN_NEXT_WRONG_PASSWORD);
  a.is("Open, a folder that cannot be read", zpf_open_next(2, ZPFM_OPEN_DEFAULT, ZPFM_ERR_ACCESS),
       ZPF_OPEN_NEXT_REPORT);
  a.is("Open Inside, not an archive", zpf_open_next(2, ZPFM_OPEN_INSIDE, ZPFM_ERR_NO_FORMAT), ZPF_OPEN_NEXT_SILENT);
  a.is("nothing said after a cancel", zpf_open_failure_silent(ZPFM_ERR_ABORTED, 0), 1);
  a.is("nor by Open Inside for no archive", zpf_open_failure_silent(ZPFM_ERR_NO_FORMAT, 1), 1);
  a.is("but by a path to no archive", zpf_open_failure_silent(ZPFM_ERR_NO_FORMAT, 0), 0);
  a.is("and for a wrong password", zpf_open_failure_silent(ZPFM_ERR_WRONG_PASSWORD, 1), 0);
  row("FM.FILE.OPEN", "what Open, View and Edit do with each item", a.wrong);
}

// FM.OPT.EDITOR, FM.FILE.VIEW, FM.FILE.DIFF: a command's words and its program, the chooser's start, the command saved
// or the system's own; Diff's two files; and a copy out of an archive: its folder and whether it can go back.
static void programs() {
  fs::path dir = work / "programs", bin = dir / "bin", z = dir / "z.zip";
  for (const char *f : {"tool", "kwrite"}) {
    put(bin / f, "#!/bin/sh\n");
    fs::permissions(bin / f, fs::perms::owner_all);
  }
  put(bin / "plain", "x");
  Answers a;
  auto listed = [](auto call) { // the words, each in brackets
    char out[4096] = "";
    int64_t count = -1;
    if (const int64_t r = call(out, int64_t(sizeof out), &count); r < 0)
      return std::to_string(r);
    std::string s;
    for (const char *w = out; count-- > 0; w += strlen(w) + 1)
      s += "[" + std::string(w) + "]";
    return s;
  };
  auto split = [&](const char *command) {
    return listed([&](char *o, int64_t n, int64_t *c) { return zpf_command_split(command, o, n, c); });
  };
  a.is("a path with a space", split(" /a b/c -x\n"), "[/a b/c -x]");
  a.is("a quoted program", split("\"/a b/c\" -x \"y z\"\t\\\"q \\\\ \\n"), "[/a b/c][-x][y z][\"q][\\][\\n]");
  a.is("a quote not closed", split("\"/a\" \"b c"), "[/a][b c]");
  a.is("a quote closed inside a word", split("\"/a\"b c"), "[\"/a\"b c]");
  a.is("an empty command", split(""), "");
  a.is("a blank command", split(" \t\n"), "");
  auto program = [&](const std::string &word) {
    return words([&](char *o, int64_t n) {
      return zpf_command_program(word.c_str(), ("/none:" + bin.string()).c_str(), o, n);
    });
  };
  const std::string tool = (bin / "tool").string(), none = "(" + std::to_string(ZPFM_ERR_NOT_FOUND) + ")";
  a.is("a program by name", program("tool"), tool);
  a.is("a program by path", program(tool), tool);
  a.is("a file that is no program", program("plain"), none);
  a.is("a path to one", program((bin / "plain").string()), none);
  a.is("a relative path", program("bin/tool"), none);
  auto start = [&](const char *command) {
    return words([&](char *o, int64_t n) { return zpf_command_browse_start(command, bin.c_str(), o, n); });
  };
  a.is("the chooser's start", start("\"tool\" -x"), tool);
  a.is("its start for a program not found", start("missing"), "missing");
  a.is("its start for no command", start(""), "");
  auto picked = [](const char *path) {
    return words([&](char *o, int64_t n) { return zpf_command_browse_chosen(path, o, n); });
  };
  a.is("a path chosen", picked(" /a b/c\n"), "/a b/c");
  auto saved = [&](int64_t which) {
    return listed([&](char *o, int64_t n, int64_t *c) { return zpf_command_read(which, "KDE", bin.c_str(), o, n, c); });
  };
  for (const char *key : {"FM/Viewer", "FM/Editor", "FM/Diff"})
    setting(key, ZPFM_SETTING_STRING, 0, "");
#ifdef __APPLE__
  a.is("the system's viewer", saved(0), "[/usr/bin/open][-a][TextEdit]");
#else
  a.is("the system's viewer", saved(0), "[" + (bin / "kwrite").string() + "]");
#endif
  a.is("no Diff chosen", saved(2), "");
  setting("FM/Editor", ZPFM_SETTING_STRING, 0, "\"/a b/c\" -x");
  a.is("the editor saved", saved(1), "[/a b/c][-x]");
  setting("FM/Editor", ZPFM_SETTING_STRING, 0, "");
  auto pair = [](std::vector<const char *> here, int64_t flat, int64_t others, const char *other, int64_t other_flat) {
    int64_t second = -1;
    char name[256] = "";
    const int64_t r = zpf_diff_pair(int64_t(here.size()), here.data(), flat, others, &other, other_flat, &second, name,
                                    sizeof name);
    return r < 0 ? std::to_string(r) : std::to_string(second) + " " + name;
  };
  a.is("Diff, two files here", pair({"a", "b"}, 0, -1, nullptr, 0), "0 b");
  a.is("Diff, one in each panel", pair({"a"}, 0, 1, "c", 0), "1 c");
  a.is("Diff, one here alone", pair({"a"}, 0, 0, nullptr, 0), "1 a");
  a.is("Diff, one in Flat View here", pair({"s/a"}, 1, 0, nullptr, 0), "1 a");
  a.is("Diff, one in Flat View in both", pair({"s/a"}, 1, 0, nullptr, 1), "1 s/a");
  a.is("Diff, one and no second panel", pair({"a"}, 0, -1, nullptr, 0), std::to_string(ZPFM_ERR_NOT_FOUND));
  a.is("Diff, three", pair({"a", "b", "c"}, 0, -1, nullptr, 0), std::to_string(ZPFM_ERR_NOT_FOUND));
  input(dir / "in");
  fs::create_directories(dir / "copy");
  fs::permissions(dir / "copy", fs::perms::owner_all);
  View v, rar;
  ZpfmUpdateCallbacks cb = callbacks();
  ZpfExternalFile *file{};
  int64_t reason = 0;
  std::string e = pack(dir / "in", z);
  e = !e.empty() ? e : v.open(z);
  e = !e.empty() ? e : rar.open(sample);
  if (int64_t r = e.empty() ? zpf_external_stage(v.id, "a.txt", (dir / "copy").c_str(), ZPF_OPEN_PURPOSE_TEXT, &cb,
                                                 &file, nullptr, nullptr, nullptr, 0) : 0)
    e = said("zpf_external_stage", r);
  if (e.empty()) {
    a.is("the copy's folder", words([&](char *o, int64_t n) { return zpf_external_folder(file, o, n); }),
         (dir / "copy").string());
    zpf_external_free(file);
    a.is("a zip takes the copy back", zpf_external_writable(v.id, &reason), 1);
    a.is("a rar does not", zpf_external_writable(rar.id, &reason), 0);
    a.is("because", reason, ZPF_OPERATION_MUTATION_READ_ONLY);
  }
  row("FM.OPT.EDITOR", "the programs that View, Edit and Diff start, and on what", e.empty() ? a.wrong : e);
}

// FM.PANEL.NAVIGATE, FM.START.PATH: the folder each path opens, a folder that can no longer be read, a path made
// absolute, and what a start path that does not open says.
static void path_opening() {
  fs::path dir = work / "opening";
  input(dir / "in");
  put(dir / "denied/x", "x");
  const std::string made = pack(dir / "in", dir / "z.zip");
  Answers a;
  Panels p;
  ZpfmFolder *f{};
  auto open = [&](const fs::path &path, int64_t mode) {
    if (int64_t r = zpf_navigation_open(p.ctx, path.c_str(), mode, nullptr, &f))
      return std::to_string(r);
    char text[4096] = "";
    ZpfmProp at{};
    zpfm_folder_get_prop(f, ZPFM_FOLDER_PROP_PATH, &at, text, sizeof text);
    const std::string s = str(at.v.str);
    return s.rfind(dir.string(), 0) == 0 ? s.substr(dir.string().size()) : s;
  };
  a.is("a typed path that ends in nothing", open(dir / "in/none/none", ZPF_NAVIGATION_NEAREST), "/in");
  a.is("a typed file that is no archive", open(dir / "in/a.txt", ZPF_NAVIGATION_NEAREST), "/in");
  a.is("a typed path inside a zip", open(dir / "z.zip/sub/none", ZPF_NAVIGATION_NEAREST), "/z.zip/sub");
  a.is("a start path that is no archive", open(dir / "in/a.txt", ZPF_NAVIGATION_START),
       std::to_string(ZPFM_ERR_NO_FORMAT));
  a.is("a start path that ends in nothing", open(dir / "in/none", ZPF_NAVIGATION_START), "/in");
  a.is("a path taken exactly", open(dir / "in/none", ZPF_NAVIGATION_EXACT), std::to_string(ZPFM_ERR_NOT_FOUND));
  a.is("a folder shown again", open(dir / "denied", ZPF_NAVIGATION_REFRESH), "/denied");
  a.is("why it is empty, when it was read", zpf_navigation_unlisted(f), 0);
  fs::permissions(dir / "denied", fs::perms::none);
  a.is("the folder, once it cannot be read", open(dir / "denied", ZPF_NAVIGATION_REFRESH), "/denied");
  a.is("why it is empty", zpf_navigation_unlisted(f), ZPFM_ERR_ACCESS);
  a.is("its items", listing(f), "");
  fs::permissions(dir / "denied", fs::perms::owner_all);
  auto absolute = [](const char *path) {
    return words([&](char *o, int64_t n) { return zpf_navigation_absolute("/a/b", path, o, n); });
  };
  a.is("../c//d/.", absolute("../c//d/."), "/a/c/d");
  a.is("an absolute path", absolute("/x/../y"), "/y");
  a.is("a path above the root", absolute("../../../z"), "/z");
  const struct { int64_t result, prompts, want; } failures[] = {
      {ZPFM_ERR_ABORTED, 0, ZPF_NAVIGATION_FAILURE_SILENT},
      {ZPFM_ERR_NO_FORMAT, 0, ZPF_NAVIGATION_FAILURE_NOT_ARCHIVE},
      {ZPFM_ERR_NO_FORMAT, 1, ZPF_NAVIGATION_FAILURE_ENCRYPTED},
      {ZPFM_ERR_WRONG_PASSWORD, 0, ZPF_NAVIGATION_FAILURE_ENCRYPTED},
      {ZPFM_ERR_ACCESS, 0, ZPF_NAVIGATION_FAILURE_ERROR}};
  for (auto &w : failures)
    a.is("a start that failed with " + std::to_string(w.result), zpf_navigation_failure(w.result, w.prompts), w.want);
  row("FM.START.PATH", "the folder each path opens, and why one does not", made.empty() ? a.wrong : made);
}

// A panel for the checks of routes: a context, its folder and its route, moved as a panel moves.
struct Panel {
  Panels p;
  ZpfmFolder *folder{};
  ZpfRoute *route{};
  Panel() { zpf_route_new(&route); }
  ~Panel() { zpf_route_free(route); }
  static ZpfRouteRequest request(int64_t kind, const char *text, int64_t is_folder = 0, int64_t flat = 0) {
    return {sizeof(ZpfRouteRequest), kind, text, "", ZPF_NAVIGATION_NEAREST, is_folder, flat, 0};
  }
  int64_t go(int64_t kind, const char *text, int64_t is_folder = 0, int64_t flat = 0) {
    const ZpfRouteRequest to = request(kind, text, is_folder, flat);
    ZpfRoute *reached{};
    int64_t r = zpf_route_open(route, p.ctx, &to, nullptr, &folder, &reached, nullptr);
    if (!r && (r = zpf_route_adopt(route, reached)))
      zpf_route_free(reached);
    return r;
  }
  std::string text(int64_t field) const {
    return words([&](char *o, int64_t n) { return zpf_route_text(route, field, o, n); });
  }
};

// FM.PANEL.NAVIGATE, FM.PANEL.ADDRESS, FM.VIEW.UP, FM.VIEW.FLAT, FM.VIEW.AUTO_REFRESH: where a panel is on disk, in a
// zip inside a zip and in Volumes: what it shows, its address list, where Up goes, what a move leaves and is watched.
static void routes() {
  fs::path dir = work / "routes", outer = dir / "outer.zip";
  input(dir / "in");
  fs::create_directories(dir / "nest");
  std::string made = pack(dir / "in", dir / "nest/inner.zip");
  made = made.empty() ? pack(dir / "nest", outer) : made;
  Answers a;
  Panel n;
  auto focused = [&]() {
    return words([&](char *o, int64_t c) { return zpf_route_focused_folder(n.route, n.folder, o, c); });
  };
  auto watched = [&](const ZpfRouteRequest *to, int64_t part) {
    return words([&](char *o, int64_t c) { return zpf_route_watch(n.route, to, part, o, c); });
  };
  const std::string root = dir.string(), in = root + "/in", inner = outer.string() + "/inner.zip";
  a.is("to a folder", n.go(ZPF_ROUTE_GO_PATH, in.c_str()), ZPFM_OK);
  a.is("the address", n.text(ZPF_ROUTE_ADDRESS), in + "/");
  a.is("Up from it", n.text(ZPF_ROUTE_PARENT) + " " + n.text(ZPF_ROUTE_UP_FOCUS), root + " in");
  a.is("the archive there", n.text(ZPF_ROUTE_ARCHIVE), "");
  a.is("an item's path", words([&](char *o, int64_t c) { return zpf_route_item_path(n.route, "sub", o, c); }),
       in + "/sub");
  choose_items(n.folder, {"a.txt"});
  a.is("the focused folder, on a file", focused(), "");
  choose_items(n.folder, {"sub"});
  a.is("the focused folder", focused(), in + "/sub");
  const ZpfRouteRequest to = Panel::request(ZPF_ROUTE_GO_PATH, root.c_str()),
                        file = Panel::request(ZPF_ROUTE_GO_PATH, outer.c_str());
  a.is("whether a folder reads an archive", zpf_route_reads_archive(n.route, &to), 0);
  a.is("whether a zip does", zpf_route_reads_archive(n.route, &file), 1);
  a.is("what is watched", watched(nullptr, ZPF_REFRESH_WATCH_PATH) + "|" + watched(nullptr, ZPF_REFRESH_WATCH_ENTRY) +
       "|" + watched(nullptr, ZPF_REFRESH_WATCH_PARENT), in + "||" + root);
  const std::string gone = in + "/gone/x";
  const ZpfRouteRequest missing = Panel::request(ZPF_ROUTE_GO_PATH, gone.c_str());
  a.is("what is, for a folder that has gone", watched(&missing, ZPF_REFRESH_WATCH_PATH) + "|" +
                                                  watched(&missing, ZPF_REFRESH_WATCH_ENTRY), in + "|gone");
  a.is("in Flat View", n.go(ZPF_ROUTE_GO_REFRESH, nullptr, 0, 1) ? -1 : zpf_route_flat(n.route), 1);
  a.is("its files", listing(n.folder, false), "a.txt 5, sub/b.bin 300000, sub/\xC3\xA9t\xC3\xA9.txt 6");
  a.is("into a zip", n.go(ZPF_ROUTE_GO_PATH, outer.c_str()), ZPFM_OK);
  a.is("not in Flat View", zpf_route_flat(n.route), 0);
  a.is("into a zip in it", n.go(ZPF_ROUTE_GO_CHILD, "inner.zip"), ZPFM_OK);
  a.is("into a folder there", n.go(ZPF_ROUTE_GO_CHILD, "sub", 1), ZPFM_OK);
  a.is("the path", n.text(ZPF_ROUTE_PATH), inner + "/sub");
  a.is("the archive", n.text(ZPF_ROUTE_ARCHIVE), inner);
  a.is("the file on disk", n.text(ZPF_ROUTE_ROOT), outer.string());
  a.is("the folder saved at Exit", n.text(ZPF_ROUTE_RESTORE), root);
  a.is("the archives open", zpf_route_depth(n.route), 2);
  a.is("the file watched", watched(nullptr, ZPF_REFRESH_WATCH_PATH), outer.string());
  ZpfAddressList *list{};
  std::string shown;
  int64_t volumes = 0, rooted = 0;
  zpf_route_address_list(n.route, &list);
  for (int64_t i = 0; i < zpf_address_list_count(list); i++) {
    ZpfAddressEntry e{};
    zpf_address_list_entry(list, i, &e);
    rooted += !i && e.kind == ZPF_ADDRESS_FOLDER && !e.indent && str(e.label) == "/" && str(e.path) == "/";
    volumes += e.kind == ZPF_ADDRESS_VOLUMES && !e.indent && str(e.path) == ZPFM_PATH_VOLUMES;
    if (str(e.path).rfind(outer.string(), 0) == 0)
      shown += std::to_string(e.kind) + str(e.label) + str(e.path).substr(root.size()) + " ";
  }
  a.is("the address list begins at the root", rooted, 1);
  a.is("the address list has Volumes", volumes, 1);
  a.is("the archives in the address list", shown,
       "1outer.zip/outer.zip 1inner.zip/outer.zip/inner.zip 0sub/outer.zip/inner.zip/sub ");
  a.is("the address list's volumes were read", zpf_address_list_volumes(list), ZPFM_OK);
  zpf_address_list_free(list);
  ZpfRoute *copy{};
  a.is("a copy for the other panel", zpf_route_copy(n.route, &copy), ZPFM_OK);
  a.is("where it is", words([&](char *o, int64_t c) { return zpf_route_text(copy, ZPF_ROUTE_PATH, o, c); }),
       inner + "/sub");
  zpf_route_free(copy);
  ZpfFlatView flat{0, 1};
  a.is("Flat View's setting in an archive", zpf_flat_view(n.route, &flat, ZPF_FLAT_VIEW_SETTING), 1);
  a.is("Flat View turned on for folders on disk", zpf_flat_view(nullptr, &flat, ZPF_FLAT_VIEW_TOGGLE), 1);
  a.is("both settings then", flat.disk * 10 + flat.archive, 11);
  a.is("Flat View in Details", zpf_list_mode_flat(ZPF_LIST_MODE_DETAILS), 1);
  a.is("Flat View in Tree view", zpf_list_mode_flat(ZPF_LIST_MODE_TREE), 0);
  const ZpfRouteRequest up = Panel::request(ZPF_ROUTE_GO_PARENT, nullptr),
                        all = Panel::request(ZPF_ROUTE_GO_PATH, ZPFM_PATH_VOLUMES);
  a.is("the archives Up leaves from a folder", zpf_route_leaving(n.route, &up), 0);
  a.is("Up", n.go(ZPF_ROUTE_GO_PARENT, nullptr), ZPFM_OK);
  a.is("the archives Up leaves then", zpf_route_leaving(n.route, &up), 1);
  a.is("the archives Volumes leaves", zpf_route_leaving(n.route, &all), 2);
  a.is("to Volumes", n.go(ZPF_ROUTE_GO_PATH, ZPFM_PATH_VOLUMES), ZPFM_OK);
  a.is("the path in Volumes", n.text(ZPF_ROUTE_PATH) + "|" + n.text(ZPF_ROUTE_ADDRESS) + "|" + n.text(ZPF_ROUTE_PARENT),
       ZPFM_PATH_VOLUMES "||");
  a.is("what is watched in Volumes", watched(nullptr, ZPF_REFRESH_WATCH_PATH),
       "(" + std::to_string(ZPFM_ERR_NOT_SUPPORTED) + ")");
  row("FM.PANEL.NAVIGATE", "where a panel is, on disk, in a zip inside a zip and in Volumes",
      made.empty() ? a.wrong : made);
}

// FM.VIEW.FOLDERS_HISTORY: the folders a panel shows are kept in Folders History, but not what Auto Refresh lists or
// what a hidden panel shows.
static void history_visits() {
  fs::path dir = work / "visits";
  for (const char *f : {"one", "two", "three"})
    fs::create_directories(dir / f);
  Answers a;
  Panel n;
  auto after = [&](const char *folder, int64_t event) { // the newest entry then
    if (int64_t r = n.go(ZPF_ROUTE_GO_PATH, (dir / folder).c_str()))
      return said("going to a folder", r);
    if (int64_t r = zpf_route_visit(n.route, n.p.ctx, event))
      return said("zpf_route_visit", r);
    char text[4096] = "";
    ZpfmProp newest{};
    zpfm_places_get(n.p.ctx, ZPFM_PLACES_HISTORY, 0, &newest, text, sizeof text);
    return fs::path(newest.kind == ZPFM_KIND_STR ? newest.v.str : "?").filename().string();
  };
  a.is("a folder listed", after("one", ZPF_ROUTE_VISIT_LISTED), "one");
  a.is("one listed by Auto Refresh", after("two", ZPF_ROUTE_VISIT_TIMER), "one");
  a.is("the panel hidden", after("two", ZPF_ROUTE_VISIT_HIDDEN), "one");
  a.is("a folder listed while hidden", after("three", ZPF_ROUTE_VISIT_LISTED), "one");
  zpf_route_visit(n.route, n.p.ctx, ZPF_ROUTE_VISIT_SHOWN);
  a.is("a folder listed once shown again", after("two", ZPF_ROUTE_VISIT_LISTED), "two");
  row("FM.VIEW.FOLDERS_HISTORY", "which folders a panel shows are kept", a.wrong);
}

// FM.DLG.NESTED_UPDATE, ZPF.NESTED.YES_NO: a changed zip inside a zip cannot be left without a question; the steps
// when its update fails and it is kept for recovery, and when it is declined.
static void leave_levels() {
  fs::path dir = work / "leave", outer = dir / "outer.zip";
  input(dir / "in");
  fs::create_directories(dir / "nest");
  std::string made = pack(dir / "in", dir / "nest/inner.zip");
  made = made.empty() ? pack(dir / "nest", outer) : made;
  if (!made.empty())
    return row("FM.DLG.NESTED_UPDATE", "leaving a zip inside a zip, changed or not", made);
  const std::string before = read(outer), kept = (dir / "item").string(), kept_copy = kept + "/inner.zip";
  Answers a;
  Panel n;
  ZpfmUpdateCallbacks cb = callbacks();
  const char *gone[] = {"a.txt"};
  auto leave = [&](const Replies &answers, std::vector<std::string> *texts) {
    ZpfCommandPlan *p{};
    ZpfPlanStep s{};
    const int64_t r = zpf_route_leave_plan(n.route, 0, 1, nullptr, nullptr, &p, &s);
    return steps(p, s, r, answers, dir, texts);
  };
  auto enter = [&](bool change) {
    ZpfOperationIdentity *id{}, *now{}, *parent{};
    const char *file = nullptr, *member = nullptr;
    a.is("into the zip in a zip", n.go(ZPF_ROUTE_GO_PATH, outer.c_str()) || n.go(ZPF_ROUTE_GO_CHILD, "inner.zip"), 0);
    a.is("its name", words([&](char *o, int64_t c) { return zpf_route_level(n.route, 1, o ? &id : nullptr, o, c); }),
         "inner.zip");
    if (!id)
      throw std::runtime_error("zpf_route_level gave no identity");
    a.is("changed at first", zpf_operation_identity_modified(id), ZPFM_FALSE);
    a.is("the level above it", zpf_operation_identity_parent(id, &parent), ZPFM_OK);
    zpf_operation_identity_get(parent, ZPF_OPERATION_IDENTITY_PHYSICAL, &file);
    zpf_operation_identity_get(id, ZPF_OPERATION_IDENTITY_MEMBER, &member);
    a.is("its file, and the member open", str(file) + " " + str(member), outer.string() + " inner.zip");
    a.is("the same level as the one above", zpf_operation_identity_same_level(id, parent), ZPFM_FALSE);
    if (change) {
      a.is("a delete in it", zpf_operation_mutation_delete(id, gone, 1, &cb), ZPFM_OK);
      a.is("changed then", zpf_operation_identity_modified(id), ZPFM_TRUE);
      a.is("the level as it is now", zpf_operation_identity_current(id, &now), ZPFM_OK);
      a.is("the same level as before", zpf_operation_identity_same_level(id, now), ZPFM_TRUE);
      zpf_operation_identity_free(now);
    }
    zpf_operation_identity_free(parent);
    zpf_operation_identity_free(id);
  };
  enter(false);
  a.is("left unchanged", leave({}, nullptr), "done");
  a.is("Up then", n.go(ZPF_ROUTE_GO_PARENT, nullptr), ZPFM_OK);
  enter(true);
  a.is("Up with no question asked", n.go(ZPF_ROUTE_GO_PARENT, nullptr), ZPFM_ERR_CHANGED);
  std::vector<std::string> texts;
  a.is("Yes, an update that fails, and its copy kept",
       leave({{ZPF_PLAN_YES, nullptr}, {ZPFM_ERR_WRITE, nullptr}, {ZPFM_OK, kept.c_str()}, {ZPFM_OK, kept_copy.c_str()},
              {ZPF_PLAN_OK, nullptr}}, &texts),
       "ask1[|inner.zip] run1+1[|inner.zip] run2 run4+1[~/item|inner.zip] ask done");
  texts.resize(5);
  a.is("the question names it", texts[0].find("inner.zip") != std::string::npos &&
       texts[0].rfind("Update archive|", 0) == 0, 1);
  a.is("the copy named", texts[4].find(kept_copy) != std::string::npos, 1);
  a.is("Up after it", n.go(ZPF_ROUTE_GO_PARENT, nullptr), ZPFM_OK);
  enter(true);
  a.is("No", leave({{ZPF_PLAN_NO, nullptr}}, nullptr), "ask1[|inner.zip] done");
  a.is("Up after No", n.go(ZPF_ROUTE_GO_PARENT, nullptr), ZPFM_OK);
  enter(true);
  a.is("a level left as declined", zpf_route_leave(n.route, 1, 1, 0), ZPFM_OK);
  a.is("Up after that", n.go(ZPF_ROUTE_GO_PARENT, nullptr), ZPFM_OK);
  a.is("the outer zip as it was", read(outer) == before, 1);
  row("FM.DLG.NESTED_UPDATE", "leaving a zip inside a zip, changed or not", a.wrong);
}

// FM.PANEL.COLUMNS, FM.FILE.VIEW: the columns a folder on disk and a zip have and an item's values in them, the sort
// by one, and the folder totals View counts.
static void metadata() {
  fs::path dir = work / "metadata", in = dir / "in";
  input(in);
  put(in / "empty", "");
  const std::string made = pack(in, dir / "z.zip");
  Answers a;
  Panels p;
  ZpfmFolder *disk = p.open(in), *zip = p.open(dir / "z.zip");
  ZpfMetadata *m{};
  auto value = [&](ZpfmFolder *f, const char *name, int64_t id) {
    char text[4096];
    ZpfMetadataValue v{};
    ZpfMetadata *now{};
    int64_t r = zpf_metadata_open(f, &now);
    r = r ? r : zpf_metadata_get(now, item(f, name), id, &v, text, sizeof text);
    const std::string s = r ? "(" + std::to_string(r) + ")" : v.kind == ZPFM_KIND_STR ? str(v.text)
                          : v.kind == ZPFM_KIND_NONE ? "none" : std::to_string(v.number);
    zpf_metadata_close(now);
    return s;
  };
  a.is("a name", value(disk, "a.txt", ZPF_META_Name), "a.txt");
  a.is("a size", value(disk, "a.txt", ZPF_META_Size), "5");
  a.is("whether sub is a folder", value(disk, "sub", ZPF_META_IsDir), std::to_string(ZPFM_TRUE));
  a.is("a CRC in a zip", value(zip, "a.txt", ZPF_META_CRC), std::to_string(crc32("hello")));
  a.is("a CRC on disk", value(disk, "a.txt", ZPF_META_CRC), "(" + std::to_string(ZPFM_ERR_NOT_SUPPORTED) + ")");
  a.is("the zip's columns read", zpf_metadata_open(zip, &m), ZPFM_OK);
  std::string columns;
  for (int64_t i = 0; i < zpf_metadata_count(m); i++) {
    ZpfMetadataColumn c{};
    zpf_metadata_column(m, i, &c);
    if (c.id == ZPF_META_Size || c.id == ZPF_META_CRC || c.id == ZPF_META_Method)
      columns += str(c.name) + (c.flags & ZPF_META_NAMED ? "? " : " ");
  }
  a.is("three of them", columns, "Size CRC Method ");
  zpf_metadata_close(m);
  zpf_metadata_resort(disk, ZPF_META_Size, ZPFM_SORT_ASC);
  a.is("sorted by size", listing(disk), "sub/, empty 0, a.txt 5");
  zpf_metadata_resort(disk, ZPF_META_Size, ZPFM_SORT_DEFAULT);
  a.is("the size clicked again", listing(disk), "sub/, a.txt 5, empty 0");
  zpf_metadata_resort(disk, ZPF_META_Name, ZPFM_SORT_DEFAULT);
  a.is("the name clicked", listing(disk), "sub/, a.txt 5, empty 0");
  a.is("a folder's totals", zpf_metadata_scan(disk, item(disk, "sub"), nullptr), ZPFM_OK);
  a.is("its size, files and folders", value(disk, "sub", ZPF_META_Size) + " " +
       value(disk, "sub", ZPF_META_NumSubFiles) +
                                          " " + value(disk, "sub", ZPF_META_NumSubDirs), "300006 2 0");
  ZpfmFolder *again = p.open(in);
  int64_t counted = -1, failed = -9;
  choose_items(again, {"a.txt"});
  zpf_metadata_scan_operated(again, nullptr, &counted, &failed);
  a.is("the folders View counts for a file", counted, 0);
  choose_items(again, {"a.txt", "sub"});
  a.is("View's count", zpf_metadata_scan_operated(again, nullptr, &counted, &failed), ZPFM_OK);
  a.is("the folders it counted, and the one that failed", std::to_string(counted) + " " + std::to_string(failed),
       "1 -1");
  a.is("sub's size then", value(again, "sub", ZPF_META_Size), "300006");
  row("FM.PANEL.COLUMNS", "items' values, the sort by one and folder totals", made.empty() ? a.wrong : made);
}

// FM.FILE.LINK: what the Link dialog proposes for a file, a folder, a link and an item that has gone.
static void link_dialog() {
  fs::path dir = work / "link-dialog";
  put(dir / "a.txt", "x");
  fs::create_directories(dir / "sub");
  fs::create_symlink("a.txt", dir / "link");
  Answers a;
  auto proposed = [&](const char *name, const char *other) {
    std::string s;
    for (int64_t field : {ZPF_LINK_FROM, ZPF_LINK_TO, ZPF_LINK_CURRENT})
      s += words([&](char *o, int64_t n) {
             return zpf_link_proposal((dir / name).c_str(), other, field, nullptr, nullptr, o, n);
           }) + "|";
    return s + std::to_string(zpf_link_default_kind((dir / name).c_str()));
  };
  const std::string root = dir.string();
  a.is("the links the system has", zpf_link_caps(), ZPF_LINK_CAP_SYMBOLIC | ZPF_LINK_CAP_HARD);
  a.is("a file", proposed("a.txt", nullptr), root + "/|" + root + "/a.txt||1");
  a.is("a file, with a second panel", proposed("a.txt", "/other"), "/other/|" + root + "/a.txt||1");
  a.is("a folder", proposed("sub", nullptr), root + "/|" + root + "/sub||0");
  a.is("a link", proposed("link", "/other"), root + "/link|a.txt|a.txt|0");
  a.is("an item that has gone", proposed("gone", nullptr), "|||0");
  row("FM.FILE.LINK", "what the Link dialog proposes", a.wrong);
}

// ZPF.VIEW.TREE: folders expanded and collapsed in place, by calls and by keys, the items hidden in one that a delete
// asks about, and the folders Auto Refresh watches.
static void tree_view() {
  fs::path dir = work / "tree";
  for (const char *f : {"a.txt", "d/e/y.txt", "d/x.txt"})
    put(dir / f, "1");
  Answers a;
  Panels p;
  ZpfTree *t{};
  zpf_tree_new(&t);
  ZpfmFolder *f = p.open(dir);
  auto about = [&](const char *name) { // its depth, flags and shown items
    ZpfTreeItem info{sizeof info, 0, 0, 0, 0};
    const int64_t r = zpf_tree_item(f, item(f, name), &info);
    return r ? std::to_string(r) : std::to_string(info.depth) + " " + std::to_string(info.flags) + " " +
        std::to_string(info.children);
  };
  a.is("an item with no tree", about("d"), std::to_string(ZPFM_ERR_NOT_SUPPORTED));
  a.is("listed as a tree", zpf_tree_list(t, dir.c_str(), f, nullptr, nullptr, nullptr), ZPFM_OK);
  a.is("the items", listing(f), "d/, a.txt 1");
  a.is("d, collapsed", about("d"), "0 17 0");
  a.is("a.txt", about("a.txt"), "0 16 0");
  a.is("d expanded", zpf_tree_expand(t, f, item(f, "d"), ZPF_TREE_ONE, nullptr, nullptr), ZPFM_OK);
  a.is("the items then", listing(f), "d/, d/e/, d/x.txt 1, a.txt 1");
  a.is("d, expanded", about("d"), "0 19 2");
  a.is("e in it", about("d/e"), "1 17 0");
  int64_t child = -1;
  zpf_tree_child(f, item(f, "d"), 1, &child);
  a.is("d's second item", child, item(f, "d/x.txt"));
  a.is("d's third", zpf_tree_child(f, item(f, "d"), 2, &child), ZPFM_ERR_INVALID_ARG);
  a.is("a file expanded", zpf_tree_expand(t, f, item(f, "a.txt"), ZPF_TREE_ONE, nullptr, nullptr),
       ZPFM_ERR_NOT_SUPPORTED);
  auto cancel = [](void *) -> int64_t { return 1; };
  a.is("all expanded, cancelled", zpf_tree_expand(t, f, item(f, "d"), ZPF_TREE_ALL, cancel, nullptr), ZPFM_ERR_ABORTED);
  a.is("all expanded", zpf_tree_expand(t, f, item(f, "d"), ZPF_TREE_ALL, nullptr, nullptr), ZPFM_OK);
  a.is("every item", listing(f), "d/, d/e/, d/e/y.txt 1, d/x.txt 1, a.txt 1");
  ZpfWatchList *w{};
  std::string watched;
  zpf_watch_subfolders(f, &w);
  for (int64_t i = 0; i < zpf_watch_count(w); i++) {
    const char *path = nullptr;
    zpf_watch_entry(w, i, &path);
    watched += str(path) + " ";
  }
  zpf_watch_free(w);
  a.is("the folders watched", watched, "d d/e ");
  int64_t hidden = -1;
  choose_items(f, {"d/x.txt"});
  zpf_tree_question(f, "IDM_DELETE", &hidden);
  a.is("the hidden items a delete asks about, none hidden", hidden, 0);
  a.is("d collapsed", zpf_tree_collapse(t, f, item(f, "d"), ZPF_TREE_ONE), ZPFM_OK);
  zpf_tree_question(f, "IDM_DELETE", &hidden);
  a.is("the hidden items a delete asks about", hidden, 1);
  a.is("the items after it", listing(f), "d/, a.txt 1");
  const ZpfListGeometry shown{sizeof shown, ZPF_LIST_MODE_TREE, 0, 9, 10, 1, 0, 0};
  auto key = [&](int64_t k) {
    int64_t at = -1;
    const int64_t r = zpf_tree_key(t, f, k, 0, &shown, &at, nullptr, nullptr);
    return r ? said("zpf_tree_key", r) : listing(f) + " @" + chosen(f, ZPFM_SEL_MARKED);
  };
  zpfm_folder_sel_apply(f, ZPFM_SEL_OP_CLICK, item(f, "d")); // no hidden item stays selected
  a.is("Right on d", key(ZPF_KEY_RIGHT), "d/, d/e/, d/e/y.txt 1, d/x.txt 1, a.txt 1 @d");
  a.is("Right again", key(ZPF_KEY_RIGHT), "d/, d/e/, d/e/y.txt 1, d/x.txt 1, a.txt 1 @d/e");
  a.is("Left on e", key(ZPF_KEY_LEFT), "d/, d/e/, d/x.txt 1, a.txt 1 @d/e");
  a.is("Left again", key(ZPF_KEY_LEFT), "d/, d/e/, d/x.txt 1, a.txt 1 @d");
  f = p.open(dir);
  zpf_tree_list(t, dir.c_str(), f, nullptr, nullptr, nullptr);
  a.is("the folder opened again", listing(f), "d/, d/e/, d/x.txt 1, a.txt 1");
  zpf_tree_free(t);
  row("ZPF.VIEW.TREE", "folders expanded and collapsed in place", a.wrong);
}

// FM.TOOLS.OPTIONS, FM.OPT.DISPLAY, FM.OPT.SHELL, FM.OPT.WORKDIR, FM.OPT.MEM_LIMIT, FM.OPT.SYSTEM: the values Options
// and the panels take from what is saved, the dialog's rows, and how the System page's cells change and are applied.
static void options_rules() {
  Answers a;
  auto number = [](const char *key, int64_t read, int64_t n, int64_t no_path = 0) {
    int64_t out = -9;
    const int64_t r = zpf_option_number(key, read, n, no_path, &out);
    return std::to_string(r) + " " + std::to_string(out);
  };
  a.is("icons, nothing saved", number("FM/ShowRealFileIcons", ZPFM_ERR_NOT_FOUND, 0), "0 1");
  a.is("the time, nothing saved", number("FM/TimePrecision", ZPFM_ERR_NOT_FOUND, 0), "0 1");
  a.is("the time, too precise", number("FM/TimePrecision", 0, 9), "0 4");
  a.is("the working folder's type out of range", number("Options/WorkDirType", 0, 3), "0 0");
  a.is("a working folder given without its path", number("Options/WorkDirType", 0, 2, 1), "0 0");
  a.is("one with it", number("Options/WorkDirType", 0, 2), "0 2");
  a.is("the largest memory limit", number("Extraction/MemLimit", 0, 4294967295), "0 0");
  a.is("a value that cannot be read", number("FM/ShowDots", ZPFM_ERR_DATA, 1), std::to_string(ZPFM_ERR_DATA) + " 0");
  const char *failed = nullptr;
  ZpfPanelOptions panel{};
  auto panels = [&]() {
    std::string s;
    for (int64_t v : {panel.show_dots, panel.real_icons, panel.full_row, panel.show_grid, panel.single_click,
                      panel.alternative})
      s += std::to_string(v);
    return s;
  };
  a.is("a panel's defaults", zpf_panel_options(nullptr, &panel, &failed), ZPFM_OK);
  a.is("which are", panels() + " " + std::to_string(panel.time_precision) + std::to_string(panel.time_utc),
       "010000 10");
  const char *shown[] = {"FM/ShowDots", "FM/ShowRealFileIcons", "FM/FullRow", "FM/ShowGrid", "FM/SingleClick",
                         "FM/AlternativeSelection"};
  for (int i = 0; i < 6; i++)
    setting(shown[i], ZPFM_SETTING_BOOL, i != 1 && i != 3);
  a.is("a panel's options", zpf_panel_options(zpfm_settings_get, &panel, &failed), ZPFM_OK);
  a.is("as saved", panels(), "101011");
  for (const char *key : shown)
    zpfm_settings_delete(key, 0);
  ZpfContextMenuOptions menu{};
  zpf_context_menu_options(nullptr, &menu, &failed);
  a.is("the 7-Zip page's defaults", std::to_string(menu.cascaded) + std::to_string(menu.icons) +
       std::to_string(menu.elim_dup), "101");
  a.is("every menu item shown", menu.flags & (ZPF_CONTEXT_MENU_EXTRACT | ZPF_CONTEXT_MENU_TEST),
       ZPF_CONTEXT_MENU_EXTRACT | ZPF_CONTEXT_MENU_TEST);
  setting("Options/CascadedMenu", ZPFM_SETTING_BOOL, 0);
  setting("Options/ContextMenu", ZPFM_SETTING_U32, ZPF_CONTEXT_MENU_TEST);
  zpf_context_menu_options(zpfm_settings_get, &menu, &failed);
  a.is("the 7-Zip page as saved", menu.cascaded == 0 && menu.flags == ZPF_CONTEXT_MENU_TEST, 1);
  zpfm_settings_delete("Options/CascadedMenu", 0);
  zpfm_settings_delete("Options/ContextMenu", 0);
  auto work_dir = [&]() {
    ZpfWorkDirOptions w{};
    const int64_t r = zpf_work_dir_options(zpfm_settings_get, &w, &failed);
    return r ? std::to_string(r) : std::to_string(w.mode) + std::to_string(w.removable_only) +
        std::to_string(w.path_saved);
  };
  for (const char *key : {"Options/WorkDirType", "Options/WorkDirPath", "Options/TempRemovableOnly"})
    zpfm_settings_delete(key, 0);
  setting("Options/TempRemovableOnly", ZPFM_SETTING_BOOL, 0);
  a.is("the working folder, no type saved", work_dir(), "010");
  setting("Options/WorkDirType", ZPFM_SETTING_U32, 2);
  a.is("one given, no path saved", work_dir(), "000");
  setting("Options/WorkDirPath", ZPFM_SETTING_STRING, 0, "/tmp");
  a.is("one given", work_dir(), "201");
  for (const char *key : {"Options/WorkDirType", "Options/WorkDirPath", "Options/TempRemovableOnly"})
    zpfm_settings_delete(key, 0);
  int64_t most = 0, typed = 0;
  const std::string unit = words([&](char *o, int64_t n) {
    return zpf_memory_limit_field(&most, &typed, nullptr, nullptr, o, n);
  });
  a.is("the largest limit typed", typed, int64_t(1) << 30);
  a.is("the unit, and a limit below the RAM", unit.rfind("GB", 0) == 0 && most >= 1 && most <= 16384, 1);
  std::string pages;
  int64_t keyed = 0;
  for (int64_t i = 0; i < zpf_options_layout_count(); i++) {
    ZpfOptionsRow r{};
    zpf_options_layout_row(i, &r);
    pages += str(r.kind) == "page" ? str(r.label) + " " : "";
    keyed += str(r.kind) == "radio" && str(r.key) == "Options/WorkDirType" && r.group == 1;
  }
  a.is("the pages", pages, "System 7-Zip Folders Editor Settings Language ");
  a.is("the working folder's choices", keyed, 3);
  ZpfOptionsRow past{};
  a.is("past the last row", zpf_options_layout_row(zpf_options_layout_count(), &past), ZPFM_ERR_INVALID_ARG);
  row("FM.TOOLS.OPTIONS", "the values Options and the panels take, and the dialog's rows", a.wrong);
}

// FM.OPT.SYSTEM: how the System page's cells change with a click or "+", and what Apply does with the changed rows.
static void associations() {
  Answers a;
  const int64_t C = ZPF_ASSOCIATION_CLEAR, O = ZPF_ASSOCIATION_OTHER, S = ZPF_ASSOCIATION_SEVENZIP;
  auto toggled = [](std::vector<ZpfAssociationCell> cells, int64_t can_clear) {
    std::vector<int64_t> all;
    for (size_t i = 0; i < cells.size(); i++)
      all.push_back(int64_t(i));
    if (int64_t r = zpf_association_toggle(cells.data(), int64_t(cells.size()), all.data(), int64_t(all.size()),
                                           can_clear))
      return std::to_string(r);
    std::string s;
    for (auto &c : cells)
      s += "COS"[c.state];
    return s;
  };
  a.is("a clear row", toggled({{C, 0, C}}, 1), "S");
  a.is("another program's", toggled({{O, 1, O}}, 1), "S");
  a.is("7zpfm's", toggled({{S, 0, S}}, 1), "C");
  a.is("7zpfm's, which cannot be cleared", toggled({{S, 0, S}}, 0), "S");
  a.is("7zpfm's, which cannot be cleared, once another's", toggled({{S, 1, O}}, 0), "O");
  a.is("a cleared row another program held", toggled({{C, 1, O}}, 1), "O");
  a.is("7zpfm's and a clear one", toggled({{S, 0, S}, {C, 0, C}}, 1), "SS");
  a.is("two of 7zpfm's", toggled({{S, 0, S}, {S, 1, O}}, 1), "CC");
  ZpfAssociationCell one{C, 0, C};
  const int64_t past = 1;
  a.is("a row past the last", zpf_association_toggle(&one, 1, &past, 1, 1), ZPFM_ERR_INVALID_ARG);
  const ZpfAssociationCell clear{C, 0, C}, other{O, 1, O};
  std::vector<ZpfAssociationRow> rows{{clear, clear, 0}, {clear, clear, 0}, {other, other, 1}, {other, other, -1}};
  auto states = [&]() {
    std::string s;
    for (auto &r : rows)
      s += "COS"[r.cell.state];
    return s;
  };
  const int64_t first = 0, last = 3;
  a.is("a row not 7zpfm's to take", zpf_association_choose(rows.data(), 4, &last, 1, 1), ZPFM_ERR_NOT_FOUND);
  a.is("a row chosen", zpf_association_choose(rows.data(), 4, &first, 1, 1), ZPFM_OK);
  a.is("its group with it", states(), "SSOO");
  zpf_association_choose(rows.data(), 4, &first, 1, 1);
  a.is("chosen again", states(), "CCOO");
  zpf_association_choose(rows.data(), 4, nullptr, 0, 1);
  a.is("\"+\" with none selected leaves another program's while a clear one changes", states(), "SSOO");
  const int64_t third = 2;
  zpf_association_choose(rows.data(), 4, &third, 1, 1);
  a.is("another program's chosen", states(), "SSSO");
  std::string given;
  auto set = [](void *to, const int64_t *chosen, int64_t n, int64_t *done) -> int64_t { // the second one fails
    for (int64_t i = 0; i < n; i++)
      *(std::string *)to += std::to_string(chosen[i]), done[i] = i == 0;
    return n > 1 ? ZPFM_ERR_WRITE : ZPFM_OK;
  };
  a.is("Apply, a row failing", zpf_association_apply(rows.data(), 4, set, &given), ZPFM_ERR_WRITE);
  a.is("the rows it gave", given, "02");
  a.is("the rows then", states(), "SSOO");
  a.is("Apply again", zpf_association_apply(rows.data(), 4, set, &given), ZPFM_OK);
  a.is("nothing more given", given, "02");
  row("FM.OPT.SYSTEM", "the System page's rows, changed and applied", a.wrong);
}

// FM.FILE.SPLIT, FM.FILE.COMBINE, FM.FAV.OPEN, FM.FAV.SET: what the Split and Combine dialogs refuse, their output and
// the sizes offered; and how the Favorites menu words a place.
static void parts_and_places() {
  fs::path dir = work / "parts-rules", out = dir / "out";
  put(dir / "big", std::string(250, 'x'));
  put(dir / "v.7z.001", std::string(100, 'x'));
  put(dir / "v.7z.002", std::string(30, 'x'));
  put(dir / "alone.001", "x");
  put(dir / "none.001", "");
  put(dir / "none.002", "");
  Answers a;
  auto check = [&](const char *name, const char *sizes, bool to = false) {
    int64_t count = -1, total = -1;
    const int64_t r = zpf_file_parts_check((dir / name).c_str(), sizes, to ? out.c_str() : nullptr, &count, &total);
    return r ? "reason " + std::to_string(r) : std::to_string(count) + " " + std::to_string(total);
  };
  a.is("250 bytes split by 100", check("big", "100b"), "3 250");
  a.is("split by 10, then 100", check("big", "10b 100b"), "4 250");
  a.is("split by nonsense", check("big", "ten"), "reason 1");
  a.is("a file that is not there", check("gone", "100b"), "reason 2");
  a.is("split by its own size", check("big", "250b"), "reason 3");
  a.is("two parts combined", check("v.7z.001", nullptr), "2 130");
  a.is("a file that is no part", check("big", nullptr), "reason 4");
  a.is("one part alone", check("alone.001", nullptr), "reason 5");
  a.is("parts with no data", check("none.001", nullptr), "reason 6");
  const std::string combined = words([&](char *o, int64_t n) {
    return zpf_file_parts_output((dir / "v.7z.001").c_str(), out.c_str(), o, n);
  });
  a.is("the file two parts make", combined, (out / "v.7z").string());
  put(out / "v.7z", "x");
  a.is("the parts, when it is there", check("v.7z.001", nullptr, true), "reason 7");
  std::string sizes;
  int64_t i = 0;
  char text[4096];
  for (; zpf_volume_size_choice(i, text, sizeof text) >= 0; i++)
    sizes += std::string(text) + ",";
  a.is("the volume sizes offered", sizes,
       "10M,100M,1000M,650M - CD,700M - CD,4092M - FAT,4480M - DVD,8128M - DVD DL,23040M - BD,");
  a.is("past the last", zpf_volume_size_choice(i, text, sizeof text), ZPFM_ERR_NOT_FOUND);
  row("FM.FILE.SPLIT", "what Split and Combine refuse, and the sizes offered", a.wrong);
  Answers b;
  auto caption = [](const std::string &stored) {
    int64_t kind = -1;
    const std::string s = words([&](char *o, int64_t n) {
      return zpf_places_caption(stored.c_str(), &kind, nullptr, nullptr, o, n);
    });
    return std::to_string(kind) + s;
  };
  b.is("a place", caption("/a/b"), "0/a/b");
  b.is("a long one", caption("/" + std::string(60, 'a') + std::string(60, 'b')),
       "0/" + std::string(49, 'a') + " ... " + std::string(50, 'b'));
  b.is("one of 100 characters", caption("/" + std::string(99, 'a')), "0/" + std::string(99, 'a'));
  b.is("one with a tab and a line's end", caption("/a\tb\n"), "0/a\\tb\\n");
  b.is("none", caption("").substr(1), "-");
  b.is("Volumes", caption(ZPFM_PATH_VOLUMES), "1Volumes");
  b.is("a route an earlier build saved", caption("zpfm:place:1").substr(0, 1), "2");
  auto entry = [](int64_t what, int64_t index, const char *stored) {
    const char *key = nullptr;
    const std::string s = words([&](char *o, int64_t n) {
      return zpf_places_menu_row(what, index, stored, &key, nullptr, nullptr, o, n);
    });
    return s + "|" + str(key);
  };
  b.is("the row that keeps a folder", entry(ZPF_PLACES_MENU_SET, 3, nullptr), "Bookmark 3|Alt+Shift+3");
  b.is("the row that opens it", entry(ZPF_PLACES_MENU_OPEN, 3, "/a"), "/a|Alt+3");
  b.is("the row of an empty one", entry(ZPF_PLACES_MENU_OPEN, 9, ""), "-|Alt+9");
  b.is("past the last row", entry(ZPF_PLACES_MENU_OPEN, ZPFM_BOOKMARK_COUNT, "").substr(0, 4),
       "(" + std::to_string(ZPFM_ERR_NOT_FOUND) + ")");
  row("FM.FAV.OPEN", "how the Favorites menu words each place", b.wrong);
}

// FM.TOOLS.TEMP_DIR: Delete Temporary Files' list of an ended session's recovery items: its cells, sort, selection,
// paths, Properties and questions.
static void scratch_list() {
  const fs::path base = work / "scratch-list";
  ZpfScratch *s{};
  char item_path[4096] = "";
  int64_t r = zpf_scratch_open(base.c_str(), "store", &s, nullptr, nullptr, nullptr, 0);
  r = r ? r : zpf_scratch_item(s, ZPF_SCRATCH_RECOVERY, item_path, sizeof item_path, nullptr, nullptr, nullptr, 0);
  if (s)
    zpf_scratch_close(s);
  if (r)
    return row("FM.TOOLS.TEMP_DIR", "the temporary files' list", said("making a scratch item", r));
  const fs::path made = item_path;
  put(made / "small.txt", "12345");
  put(made / "big.bin", std::string(20480, 'x'));
  put(made / "sub/only.txt", "1");
  Answers a;
  ZpfScratchList *l{};
  const std::string relative = made.lexically_relative(fs::canonical(base / "store")).string();
  a.is("the item listed", zpf_scratch_list_open(base.c_str(), "store", relative.c_str(), ZPF_SCRATCH_COL_NAME, 0,
                                                ZPF_SCRATCH_LIST_DOTS, &l, nullptr, nullptr, nullptr, 0), ZPFM_OK);
  if (!l)
    return row("FM.TOOLS.TEMP_DIR", "the temporary files' list", a.wrong);
  auto cell = [&](int64_t at, int64_t column) {
    return words([&](char *o, int64_t n) { return zpf_scratch_list_cell(l, at, column, nullptr, nullptr, o, n); });
  };
  std::string rows;
  for (int64_t i = 0; i < zpf_scratch_list_count(l); i++)
    rows += cell(i, ZPF_SCRATCH_COL_NAME) + "|" + cell(i, ZPF_SCRATCH_COL_SIZE) + "|" + cell(i, ZPF_SCRATCH_COL_FILES) +
        "|" + cell(i, ZPF_SCRATCH_COL_NAME2) + "|" + std::to_string(zpf_scratch_list_row(l, i)) + " ";
  a.is("its rows", rows, "..||||5 sub|1|1|only.txt|17 big.bin|20 KB|||16 small.txt|5|||16 "); // 16: asked twice
  a.is("past the last row", zpf_scratch_list_row(l, 4), ZPFM_ERR_INVALID_ARG);
  std::string headers;
  for (int64_t c = 0; c < 6; c++)
    headers += words([&](char *o, int64_t n) { return zpf_scratch_list_header(c, nullptr, nullptr, o, n); }) + " ";
  a.is("the headers", headers, "Name Modified Size Files Folders Name-2 ");
  a.is("Name clicked again", zpf_scratch_list_sort_next(ZPF_SCRATCH_COL_NAME, 0, ZPF_SCRATCH_COL_NAME), 1);
  a.is("Size clicked", zpf_scratch_list_sort_next(ZPF_SCRATCH_COL_NAME, 0, ZPF_SCRATCH_COL_SIZE), 1);
  a.is("Name-2 clicked", zpf_scratch_list_sort_next(ZPF_SCRATCH_COL_SIZE, 1, ZPF_SCRATCH_COL_NAME2), 0);
  int64_t picked[8] = {-1}, focused = -1;
  const char *names[] = {"small.txt", "sub"};
  a.is("two rows kept selected", zpf_scratch_list_focus(l, names, 2, "small.txt", picked, &focused), 2);
  a.is("they, and the focus", picked[0] * 100 + picked[1] * 10 + focused, 133);
  a.is("none kept", zpf_scratch_list_focus(l, nullptr, 0, nullptr, picked, &focused), 1);
  a.is("the first row then", picked[0] * 10 + focused, 0);
  auto text = [&](int64_t what) {
    return words([&](char *o, int64_t n) { return zpf_scratch_list_text(l, what, nullptr, nullptr, o, n); });
  };
  a.is("the title", text(ZPF_SCRATCH_TEXT_TITLE), "Delete Temporary Files");
  a.is("the folder", text(ZPF_SCRATCH_TEXT_RELATIVE), relative);
  a.is("the one above", text(ZPF_SCRATCH_TEXT_PARENT), fs::path(relative).parent_path().string());
  a.is("its name there", text(ZPF_SCRATCH_TEXT_LEFT), made.filename().string());
  auto path = [&](int64_t at, int64_t full) {
    return words([&](char *o, int64_t n) { return zpf_scratch_list_path(l, at, full, o, n); });
  };
  a.is("a row's path in the store", path(3, 0), relative + "/small.txt");
  a.is("its whole path", path(3, 1), (made / "small.txt").string());
  auto properties = [&](int64_t at) {
    return words([&](char *o, int64_t n) { return zpf_scratch_list_properties(l, at, nullptr, nullptr, o, n); });
  };
  a.is("a file's Properties name it and its size",
       properties(3).find("small.txt") != std::string::npos && properties(3).find("5") != std::string::npos, 1);
  a.is("a folder's name its one file", properties(1).find("only.txt") != std::string::npos, 1);
  const int64_t both[] = {2, 3};
  auto question = [&](int64_t part) {
    return words([&](char *o, int64_t n) {
      return zpf_scratch_list_question(l, both, 2, part, nullptr, nullptr, o, n);
    });
  };
  a.is("Delete's question names both", question(1).find("big.bin") != std::string::npos &&
       question(1).find("small.txt") != std::string::npos, 1);
  a.is("the second one, for recovery copies", question(2).empty(), 0);
  fs::remove(made / "small.txt");
  a.is("the Properties of a file that has gone", properties(3).substr(0, 1), "(");
  zpf_scratch_list_close(l);
  row("FM.TOOLS.TEMP_DIR", "the temporary files' list: cells, sort, selection and questions", a.wrong);
}

// FM.PANEL.DND, ZPF.DRAG.COMPAT, FM.EDIT.CLIPBOARD, FM.FILE.COPY_TO: what each drop does, with its keys and menu; the
// folder Copy and Add propose; and the files another program may give.
static void drops() {
  fs::path dir = work / "drops";
  put(dir / "a.txt", "x");
  put(dir / "sub/a.txt", "x");
  Answers a;
  // target, window, folder row, own, right button, key, allowed, same volume, source panel
  auto drop = [](std::vector<int64_t> v) {
    return ZpfDropRequest{sizeof(ZpfDropRequest), v[0], v[1], v[2], v[3], v[4], v[5], v[6], v[7], v[8]};
  };
  const int64_t both = ZPF_DROP_ALLOW_COPY | ZPF_DROP_ALLOW_MOVE;
  const struct { const char *what; std::vector<int64_t> r; int64_t want; } drops[] = {
      {"on a folder", {0, 0, 0, 1, 0, 0, both, 0, 0}, 0},
      {"on a folder, the same volume", {0, 0, 0, 1, 0, 0, both, 1, 0}, ZPF_DROP_MOVE},
      {"with the copy key", {0, 0, 0, 1, 0, ZPF_DROP_KEY_COPY, both, 1, 0}, 0},
      {"with the move key", {0, 0, 0, 1, 0, ZPF_DROP_KEY_MOVE, both, 0, 0}, ZPF_DROP_MOVE},
      {"with the link key", {0, 0, 0, 1, 0, ZPF_DROP_KEY_LINK, both, 0, 0}, ZPF_DROP_REFUSE},
      {"that only copies, the same volume", {0, 0, 0, 1, 0, 0, ZPF_DROP_ALLOW_COPY, 1, 0}, 0},
      {"that allows nothing", {0, 0, 0, 1, 0, 0, 0, 1, 0}, ZPF_DROP_REFUSE},
      {"on a folder's row", {0, 0, 1, 1, 0, 0, both, 0, 0}, ZPF_DROP_TO_ROW},
      {"on its own panel", {0, 0, 0, 1, 0, 0, both, 1, 1}, ZPF_DROP_REFUSE},
      {"of another program's files", {0, 0, 0, 0, 0, 0, both, 1, 0}, ZPF_DROP_ADD},
      {"on an archive", {1, 0, 0, 1, 0, 0, both, 0, 0}, ZPF_DROP_CONFIRM},
      {"on Volumes", {2, 0, 0, 1, 0, 0, both, 0, 0}, ZPF_DROP_REFUSE},
      {"on the window", {0, 1, 0, 0, 0, 0, both, 0, 0}, ZPF_DROP_ADD}};
  for (auto &d : drops) {
    const ZpfDropRequest r = drop(d.r);
    a.is(std::string("a drop ") + d.what, zpf_transfer_drop(&r), d.want);
  }
  const ZpfDropRequest menu = drop({0, 0, 1, 1, 1, 0, both, 0, 0}), archive = drop({1, 0, 0, 1, 1, 0, both, 0, 0});
  a.is("a right-button drop",
       zpf_transfer_drop(&menu) & (ZPF_DROP_MENU | ZPF_DROP_MENU_COPY | ZPF_DROP_MENU_MOVE | ZPF_DROP_MENU_COPY_TO),
       ZPF_DROP_MENU | ZPF_DROP_MENU_COPY | ZPF_DROP_MENU_MOVE);
  a.is("its Move", zpf_transfer_drop_choice(&menu, ZPF_DROP_MENU_MOVE), ZPF_DROP_MOVE | ZPF_DROP_TO_ROW);
  a.is("its Cancel", zpf_transfer_drop_choice(&menu, 0), ZPF_DROP_REFUSE);
  a.is("an item it does not offer", zpf_transfer_drop_choice(&menu, ZPF_DROP_MENU_COPY_TO), ZPFM_ERR_INVALID_ARG);
  a.is("Copy to an archive", zpf_transfer_drop_choice(&archive, ZPF_DROP_MENU_COPY_TO), ZPF_DROP_CONFIRM);
  std::string keys;
  for (int64_t k = 0; k < 8; k++) // copy, move and link held, as bits
    keys += std::to_string(zpf_transfer_drop_key(k & 1, k >> 1 & 1, k >> 2));
  a.is("the keys held", keys.substr(0, 7), "0123300");
  a.is("the panel of a drop on the window", zpf_transfer_drop_panel(1, ZPF_DROP_NO_PANEL, 1), 1);
  a.is("during a drag from the focused one", zpf_transfer_drop_panel(1, 1, 1), 0);
  a.is("with one panel", zpf_transfer_drop_panel(0, 0, 0), 0);
  const std::string root = dir.string(), temporary = getenv("TMPDIR") + std::string("/x/a.txt");
  auto proposed = [](const char *folder, const std::string &first) {
    return words([&](char *o, int64_t n) { return zpf_transfer_drop_folder(folder, first.c_str(), nullptr, o, n); });
  };
  a.is("Add's folder for a drop on a folder", proposed("/a/b", root + "/a.txt"), "/a/b");
  a.is("on the window with no folder", proposed(nullptr, "/a/b/c.txt"), "/a/b");
  a.is("for a file in the temporary folder", proposed(nullptr, temporary), getenv("HOME"));
  row("FM.PANEL.DND", "what each drop does, by where, what and with which key", a.wrong);
  Answers b;
  auto offer = [](const std::string &folder, const char *other, const char *name) {
    return words([&](char *o, int64_t n) { return zpf_transfer_offer(folder.c_str(), other, name, o, n); });
  };
  b.is("Copy offers the other panel's folder", offer(root, "/b", nullptr), "/b/");
  b.is("nothing for Volumes there", offer(root, ZPFM_PATH_VOLUMES, nullptr), "");
  b.is("with one panel, its folder", offer(root + "/gone/x", nullptr, nullptr), root + "/");
  b.is("Copy to Same, the item's name", offer(root, "/b", "sub/a.txt"), "a.txt");
  auto target = [](const std::string &folder) {
    return words([&](char *o, int64_t n) { return zpf_transfer_target_offer(folder.c_str(), o, n); });
  };
  b.is("one panel's folder, in a file", target(root + "/a.txt/x"), root + "/");
  b.is("one panel in Volumes", target(ZPFM_PATH_VOLUMES), "");
  auto sources = [&](std::vector<std::string> paths) {
    std::vector<const char *> list;
    for (auto &p : paths)
      list.push_back(p.c_str());
    int64_t index = -1, error = 0;
    const int64_t r = zpf_transfer_sources_check(list.data(), int64_t(list.size()), &index, &error);
    return std::to_string(r) + (r ? " " + std::to_string(index) : "");
  };
  const std::string one = root + "/a.txt", sub = root + "/sub", two = sub + "/a.txt";
  b.is("two files given", sources({one, sub}), "0");
  b.is("one that has gone", sources({root + "/gone"}), "0");
  b.is("a relative path", sources({one, "a.txt"}), "1 1");
  b.is("a path with ..", sources({root + "/sub/../a.txt"}), "1 0");
  b.is("one given twice", sources({one, one}), "3 1");
  b.is("two of one name", sources({one, two}), "4 1");
  b.is("a folder and a file in it", sources({sub, two}).substr(0, 1), "5");
  const char *here[] = {one.c_str()}, *gone[] = {"/no/such/file"};
  b.is("a file and its folder on one volume", zpf_transfer_same_volume(here, 1, root.c_str()), 1);
  b.is("a file and /dev", zpf_transfer_same_volume(here, 1, "/dev"), 0);
  b.is("a file that has gone", zpf_transfer_same_volume(gone, 1, root.c_str()), 0);
  setting("FM/ArchiveDragCompatibility", ZPFM_SETTING_BOOL, 1);
  b.is("items extracted before a drag, once set", zpf_archive_drag_compatibility(), 1);
  zpfm_settings_delete("FM/ArchiveDragCompatibility", 0);
  b.is("when not", zpf_archive_drag_compatibility(), 0);
  row("FM.FILE.COPY_TO", "the folder a copy proposes, and the files another program may give", b.wrong);
}

// ZPF.HELP.CAPABILITIES, FM.FILE.PROPERTIES, FM.FILE.OPEN: what the core says of itself, its formats, a failed call and
// an item's Properties; how a file opens; the viewer saved; and each setting's scope and name.
static void core_facts() {
  fs::path dir = work / "facts";
  input(dir / "in");
  const std::string made = pack(dir / "in", dir / "z.zip");
  Answers a;
  Panels p;
  a.is("what the core can do", zpfm_caps(), ZPFM_CAP_ALL & ~(ZPFM_CAP_ALT_STREAMS | ZPFM_CAP_CODEC_ICONS));
  char text[4096] = "";
  ZpfmProp v{};
  int64_t formats = 0;
  zpfm_format_count(&formats);
  a.is("its version", zpfm_ctx_get_prop(p.ctx, ZPFM_INFO_ENGINE_VERSION, &v, text, sizeof text), ZPFM_OK);
  a.is("the version a number", v.kind == ZPFM_KIND_STR && isdigit((unsigned char)text[0]) && strchr(text, '.'), 1);
  zpfm_ctx_get_prop(p.ctx, ZPFM_INFO_FORMAT_COUNT, &v, nullptr, 0);
  a.is("its formats", v.v.i64, formats);
  a.is("a property it has not", zpfm_ctx_get_prop(p.ctx, 99, &v, nullptr, 0), ZPFM_ERR_NOT_FOUND);
  std::string found;
  for (int64_t i = 0; i < formats; i++) {
    char name[256] = "", ext[1024] = "";
    ZpfmProp n{}, e{}, update{};
    zpfm_format_get_prop(i, ZPFM_FMT_PROP_NAME, &n, name, sizeof name);
    zpfm_format_get_prop(i, ZPFM_FMT_PROP_EXT, &e, ext, sizeof ext);
    zpfm_format_get_prop(i, ZPFM_FMT_PROP_UPDATE, &update, nullptr, 0);
    if (!strcmp(name, "7z") || !strcmp(name, "Rar5"))
      found += std::string(name) + " " + ext + " " + (update.v.i64 == ZPFM_TRUE ? "written" : "read") + ",";
  }
  a.is("7z and Rar5", found.size() > 10 && found.find("7z 7z written,") != found.npos &&
       found.find("read,") != found.npos, 1);
  a.is("a format past the last", zpfm_format_get_prop(formats, ZPFM_FMT_PROP_NAME, &v, text, sizeof text),
       ZPFM_ERR_NOT_FOUND);
  a.is("a format's property it has not", zpfm_format_get_prop(0, 99, &v, text, sizeof text), ZPFM_ERR_NOT_SUPPORTED);
  ZpfmCtx *bad{};
  a.is("a message when there is none", zpfm_last_message(p.ctx, text, sizeof text), 0);
  a.is("an option no context has", zpfm_open("bogus", &bad), ZPFM_ERR_INVALID_ARG);
  const int64_t needed = zpfm_last_message(bad, nullptr, 0);
  a.is("its message", zpfm_last_message(bad, text, sizeof text), needed);
  a.is("the option named", std::string(text).find("bogus") != std::string::npos && needed == int64_t(strlen(text)) + 1,
       1);
  zpfm_last_message(bad, text, 2);
  a.is("the message in too little room", text, "");
  zpfm_close(bad);
  ZpfmFolder *zip = p.open(dir / "z.zip");
  ZpfmProperties *rows{};
  std::string values;
  choose_items(zip, {"a.txt"});
  a.is("a.txt's Properties", zpfm_properties_open(zip, &rows), ZPFM_OK);
  for (int64_t i = 0; i < zpfm_properties_count(rows); i++) {
    ZpfmPropertyRow r{};
    zpfm_properties_get(rows, i, &r);
    values += str(r.name) + "=" + str(r.value) + "\n";
  }
  zpfm_properties_close(rows);
  a.is("its name and size there", values.find("Name=a.txt\n") != std::string::npos &&
       values.find("Size=5\n") != std::string::npos, 1);
  a.is("no Properties", zpfm_properties_count(nullptr), ZPFM_ERR_INVALID_ARG);
  a.is("a folder closed", zpfm_folder_close(p.ctx, zip), ZPFM_OK);
  a.is("closed again", zpfm_folder_close(p.ctx, zip), ZPFM_ERR_INVALID_ARG);
  a.is("Open, a zip", zpfm_launch_policy("a.zip", ZPFM_OPEN_DEFAULT), ZPFM_LAUNCH_INTERNAL | ZPFM_LAUNCH_EXTERNAL);
  a.is("Open, a document", zpfm_launch_policy("a.txt", ZPFM_OPEN_DEFAULT), ZPFM_LAUNCH_EXTERNAL);
  a.is("Open Inside, a document", zpfm_launch_policy("a.txt", ZPFM_OPEN_INSIDE), ZPFM_LAUNCH_INTERNAL);
  a.is("Open Outside, a zip", zpfm_launch_policy("a.zip", ZPFM_OPEN_OUTSIDE), ZPFM_LAUNCH_EXTERNAL);
  setting("FM/Viewer", ZPFM_SETTING_STRING, 0, "/a b/view");
  auto viewer = [&](int64_t capacity) { return zpfm_launch_command(0, text, capacity); };
  a.is("the viewer saved", viewer(sizeof text) < 0 ? "?" : text, "/a b/view");
  a.is("in too little room", viewer(3), ZPFM_ERR_INVALID_ARG);
  setting("FM/Viewer", ZPFM_SETTING_STRING, 0, "");
  a.is("none saved", viewer(sizeof text) < 0 ? "?" : text, "");
  auto scope = [](const char *key) {
    int64_t s = 0;
    const int64_t r = zpfm_settings_scope(key, &s);
    return r ? r : s;
  };
  a.is("a preference's scope", scope("FM/ShowDots"), ZPFM_SETTINGS_SHARED);
  a.is("a panel's folder's", scope("FM/PanelPath0"), ZPFM_SETTINGS_LOCAL);
  a.is("an unknown key's", scope("Other/Key"), ZPFM_SETTINGS_LOCAL);
  std::string names;
  setting("Facts/b", ZPFM_SETTING_U32, 1);
  setting("Facts/a", ZPFM_SETTING_U32, 1);
  setting("Facts/deeper/c", ZPFM_SETTING_U32, 1);
  for (int64_t i = 0; !zpfm_settings_name("Facts", i, text, sizeof text); i++)
    names += std::string(text) + " ";
  a.is("the names under a key", names, "a b ");
  a.is("past the last name", zpfm_settings_name("Facts", 2, text, sizeof text), ZPFM_ERR_NOT_FOUND);
  zpfm_settings_delete("Facts", 1);
  row("ZPF.HELP.CAPABILITIES", "what the core says of itself, its formats, an item and a setting",
      made.empty() ? a.wrong : made);
}

// FM.EDIT.CLIPBOARD, FM.PANEL.DND: files as other Linux programs give and take them, and Ark's drag of archive items.
static void linux_files() {
#ifdef __APPLE__
  skip("FM.EDIT.CLIPBOARD", "files given to and taken from Linux programs", "Linux only");
#else
  Answers a;
  const char *paths[] = {"/a b/\xC3\xA9#%", "/c"};
  auto encoded = [&](int64_t format, int64_t cut) {
    std::string out(4096, 0);
    const int64_t n = zpf_file_list_encode(format, paths, 2, cut, &out[0], 4096);
    return n < 0 ? std::to_string(n) : out.substr(0, size_t(n));
  };
  a.is("the first format", str(zpf_file_list_format(ZPF_FILE_LIST_URIS)), "text/uri-list");
  a.is("KDE's", str(zpf_file_list_format(ZPF_FILE_LIST_KDE_CUT)), "application/x-kde-cutselection");
  a.is("GNOME's", str(zpf_file_list_format(ZPF_FILE_LIST_GNOME)), "x-special/gnome-copied-files");
  a.is("another", str(zpf_file_list_format(9)), "(none)");
  const std::string uris = encoded(ZPF_FILE_LIST_URIS, 1), gnome = encoded(ZPF_FILE_LIST_GNOME, 1);
  a.is("two files' URLs", uris, "file:///a%20b/%C3%A9%23%25\r\nfile:///c\r\n");
  a.is("GNOME's list", gnome.substr(0, 40), "cut\nfile:///a%20b/%C3%A9%23%25\nfile:///c");
  a.is("KDE's marker", encoded(ZPF_FILE_LIST_KDE_CUT, 1) + encoded(ZPF_FILE_LIST_KDE_CUT, 0), "10");
  auto decoded = [](const std::string &u, const std::string &g, const std::string &k) {
    ZpfFileList *list{};
    auto data = [](const std::string &s) { return s.empty() ? nullptr : s.data(); };
    const int64_t r = zpf_file_list_decode(data(u), int64_t(u.size()), data(g), int64_t(g.size()), data(k),
                                           int64_t(k.size()), &list);
    if (r)
      return "refusal " + std::to_string(r);
    std::string s = zpf_file_list_cut(list) ? "cut" : "copy";
    for (int64_t i = 0; i < zpf_file_list_count(list); i++)
      s += " " + str(zpf_file_list_path(list, i));
    s += zpf_file_list_path(list, zpf_file_list_count(list)) ? " more" : "";
    zpf_file_list_free(list);
    return s;
  };
  a.is("what was given, taken", decoded(uris, gnome, "1"), "cut /a b/\xC3\xA9#% /c");
  a.is("URLs alone", decoded("# note\r\nfile://localhost/d/\r\n", "", ""), "copy /d");
  a.is("a path with ..", decoded("file:///a/../b\r\n", "", ""), "copy /a/../b");
  a.is("a % that starts no escape", decoded("file:///a%zz\r\n", "", ""), "copy /a%zz");
  a.is("no file", decoded("# note\r\n", "", ""), "refusal 1");
  a.is("GNOME's list with no operation", decoded("", "move\nfile:///a", ""), "refusal 2");
  a.is("lists of other files", decoded("file:///a\r\n", "copy\nfile:///b", ""), "refusal 3");
  a.is("a marker that is not 0 or 1", decoded("file:///a\r\n", "", "2"), "refusal 4");
  a.is("markers that disagree", decoded("file:///a\r\n", "copy\nfile:///a", "1"), "refusal 5");
  a.is("a file elsewhere", decoded("https://example.com/a\r\n", "", ""), "refusal 6");
  a.is("a NUL in a URL", decoded("file:///a%00b\r\n", "", ""), "refusal 7");
  row("FM.EDIT.CLIPBOARD", "files given to and taken from other programs", a.wrong);
  Answers b;
  const fs::path dir = work / "ark";
  fs::create_directories(dir / "to here");
  ZpfArkRequest one{}, two{};
  one.struct_size = two.struct_size = sizeof one;
  b.is("a drag", zpf_ark_request_begin(&one), ZPFM_OK);
  zpf_ark_request_begin(&two);
  b.is("its path", std::string(one.path).rfind("/org/7zpfm/drag/d", 0) == 0 && strlen(one.path) == 49, 1);
  b.is("another's is its own", strcmp(one.path, two.path) != 0, 1);
  char folder[4097] = "";
  auto take = [&](ZpfArkRequest *r, int64_t busy, const std::string &to) {
    return zpf_ark_request_take(r, busy, to.c_str(), folder, sizeof folder);
  };
  b.is("while another extraction runs", take(&one, 1, dir.string()), ZPF_ARK_BUSY);
  b.is("to a folder that is not there", take(&one, 0, (dir / "gone").string()), ZPF_ARK_FOLDER);
  b.is("to a folder", take(&one, 0, "file://" + dir.string() + "/to%20here"), ZPFM_OK);
  b.is("the folder", folder, fs::canonical(dir / "to here").string());
  b.is("a second time", take(&one, 0, dir.string()), ZPF_ARK_USED);
  b.is("the other, by a path", take(&two, 0, dir.string()), ZPFM_OK);
  row("FM.PANEL.DND", "archive items dragged as Ark drags them", b.wrong);
#endif
}

// FM.OPT.SYSTEM, ZPF.RESOURCES.PROCESSES, FM.CTX.EMAIL: the System page's rows as this desktop has them, what the
// system says of itself, and a program started, watched and ended.
static void linux_system() {
#ifdef __APPLE__
  skip("ZPF.RESOURCES.PROCESSES", "programs, the desktop's types and the system", "Linux only");
#else
  Answers a;
  const fs::path home = getenv("HOME"), globs = home / ".local/share/mime/globs2",
      list = home / ".config/mimeapps.list";
  const std::string globs_before = read(globs), list_before = read(list);
  auto shown = [](const char *extension) {
    ZpfDesktopRows *rows{};
    char message[1024] = "";
    if (int64_t r = zpf_desktop_rows(&rows, nullptr, nullptr, message, sizeof message))
      return said("zpf_desktop_rows", r) + message;
    std::string s;
    int64_t types = 0;
    while (zpf_desktop_archive_type(types))
      types++;
    for (int64_t i = 0; i < zpf_desktop_rows_count(rows); i++) {
      ZpfDesktopRow r{};
      zpf_desktop_rows_get(rows, i, &r);
      if (str(r.extension) == extension)
        s = str(r.type) + " " + std::to_string(r.usable) + " " + str(r.holder);
    }
    s += zpf_desktop_rows_count(rows) == types ? "" : " not a row for each type";
    zpf_desktop_rows_free(rows);
    return s;
  };
  put(globs, "90:application/x-7z-compressed:*.7z\n");
  put(list, "[Default Applications]\napplication/x-7z-compressed=other.desktop;more.desktop;\n");
  a.is("7z files, another program's", shown("7z"), "application/x-7z-compressed 1 other.desktop");
  put(globs, "90:text/x-odd:*.7z\n");
  a.is("7z files that the desktop takes for text", shown("7z").substr(0, 12), "text/x-odd 0");
  put(globs, globs_before);
  put(list, list_before);
  std::string launchers = " ";
  for (int64_t i = 0; const char *t = zpf_desktop_launcher_type(i); i++)
    launchers += std::string(t) + " ";
  for (const char *t : {" application/x-desktop ", " application/x-executable ", " application/x-shellscript "})
    a.is(std::string("a type asked about:") + t, launchers.find(t) != std::string::npos, 1);
  std::map<std::string, std::string> displays;
  for (const char *v : {"DISPLAY", "WAYLAND_DISPLAY"}) {
    if (const char *now = getenv(v))
      displays[v] = now;
    unsetenv(v);
  }
  a.is("no display", zpf_desktop_has_display(), 0);
  setenv("WAYLAND_DISPLAY", "wayland-9", 1);
  a.is("a Wayland display", zpf_desktop_has_display(), 1);
  unsetenv("WAYLAND_DISPLAY");
  setenv("DISPLAY", ":9", 1);
  a.is("an X11 display", zpf_desktop_has_display(), 1);
  unsetenv("DISPLAY");
  for (auto &[name, value] : displays)
    setenv(name.c_str(), value.c_str(), 1);
  const struct passwd *user = getpwuid(geteuid());
  a.is("the user", words([](char *o, int64_t n) { return zpf_system_user_name(o, n); }), user ? user->pw_name : "?");
  a.is("the memory", zpf_system_ram(), int64_t(sysconf(_SC_PHYS_PAGES)) * sysconf(_SC_PAGESIZE));
  row("FM.OPT.SYSTEM", "the types this desktop has, and what the system says of itself", a.wrong);
  Answers b;
  const fs::path dir = fs::canonical(work) / "process";
  fs::create_directories(dir);
  auto start = [&](const char *script, const char *const *environment, int64_t flags, ZpfProcess **p) {
    const char *argv[] = {"sh", "-c", script};
    int64_t error = 0;
    return environment ? zpf_process_start_with("/bin/sh", argv, 3, dir.c_str(), environment, flags, p, &error)
                       : zpf_process_start("/bin/sh", argv, 3, dir.c_str(), flags, p, &error);
  };
  auto output = [](ZpfProcess *p) { return words([&](char *o, int64_t n) { return zpf_process_output(p, o, n); }); };
  const char *environment[] = {"ZPF_CHECK=set", nullptr};
  ZpfProcess *p{};
  int64_t status = -1;
  if (int64_t r = start("pwd >&2; echo $ZPF_CHECK >&2; echo out; exit 3", environment, ZPF_PROCESS_KEEP_OUTPUT, &p))
    return row("ZPF.RESOURCES.PROCESSES", "a program started", said("zpf_process_start_with", r));
  pollfd ended{int(zpf_process_fd(p)), POLLIN, 0};
  b.is("a program's end told", ended.fd < 0 || poll(&ended, 1, 20000) == 1, 1);
  b.is("waited for", zpf_process_wait(p, 20000, &status), 1);
  b.is("its status", status, 3);
  b.is("its folder, variable and errors", output(p), dir.string() + "\nset\n");
  zpf_process_free(p);
  b.is("7zpfm's own variable", getenv("ZPF_CHECK") == nullptr, 1);
  for (bool kill : {true, false}) {
    if (int64_t r = start("echo lost >&2; exec sleep 60", nullptr, 0, &p))
      return row("ZPF.RESOURCES.PROCESSES", "a program started", said("zpf_process_start", r));
    b.is("one that runs", zpf_process_wait(p, 0, &status), 0);
    b.is(kill ? "killed" : "ended", kill ? zpf_process_kill(p) : zpf_process_end(p), ZPFM_OK);
    b.is("its end", zpf_process_wait(p, 20000, &status), 1);
    b.is("the signal", status, -SIGKILL);
    b.is("its errors, not kept", output(p), "");
    zpf_process_free(p);
  }
  const char *argv[] = {"none"};
  int64_t error = 0;
  p = nullptr;
  b.is("a program that is not there", zpf_process_start((dir / "none").c_str(), argv, 1, nullptr, 0, &p, &error) < 0 &&
       !p, 1);
  b.is("why", error, ENOENT);
  b.is("a mail attachment's name",
       words([](char *o, int64_t n) { return zpf_mail_attachment_name("a,b\\c\n d.7z", o, n); }), "a_b_c_ d.7z");
  row("ZPF.RESOURCES.PROCESSES", "a program started, watched and ended", b.wrong);
#endif
}

// FM.FILE.RENAME, FM.FILE.CREATE_FOLDER, FM.TEST.RUN: the item focused after each, the folder an item is in, never
// through a link; and an archive's items tested from its view, with a report.
static void after_changes() {
  fs::path dir = work / "after-changes", z = dir / "z.zip";
  input(dir / "in");
  fs::create_directory_symlink("in", dir / "link");
  Answers a;
  auto focus = [](int64_t operation, const char *name, const char *value, int64_t succeeded) {
    char out[256] = "";
    const int64_t r = zpf_mutate_focus(operation, name, value, succeeded, out, sizeof out);
    return r < 0 || r != int64_t(strlen(out)) ? "(" + std::to_string(r) + ")" : std::string(out);
  };
  a.is("after a rename", focus(ZPFM_MUTATE_RENAME, "sub/a.txt", "b.txt", 1), "sub/b.txt");
  a.is("after one that failed", focus(ZPFM_MUTATE_RENAME, "sub/a.txt", "b.txt", 0), "sub/a.txt");
  a.is("after folders are made", focus(ZPFM_MUTATE_CREATE_FOLDER, "", "x/y", 1), "x");
  a.is("after a file could not be", focus(ZPFM_MUTATE_CREATE_FILE, "", "f", 0), "");
  char folder[4096] = "";
  int64_t error = 0;
  auto holds = [&](const char *name) {
    return zpf_mutate_path_folder(dir.c_str(), name, folder, sizeof folder, &error);
  };
  a.is("the folder of in/sub/b.bin", holds("in/sub/b.bin"), int64_t((dir / "in/sub").string().size()));
  a.is("which is", folder, (dir / "in/sub").string());
  a.is("one through a link", holds("link/a.txt") < 0, 1);
  View v;
  std::string made = pack(dir / "in", z), report;
  made = made.empty() ? v.open(z) : made;
  auto keep = [](void *to, const char *text) { *(std::string *)to += text; };
  ZpfmUpdateCallbacks cb = callbacks();
  const char *chosen_item[] = {"a.txt"};
  if (made.empty())
    a.is("a.txt tested in its zip",
         zpf_operation_read_verify_text(v.id, chosen_item, 1, "Test", &cb.read, &report, keep, nullptr, nullptr),
         ZPFM_OK);
  a.is("its report says there are no errors", report.find("There are no errors") != report.npos, 1);
  row("FM.FILE.RENAME", "the item focused after a change, its folder, and an item tested",
      made.empty() ? a.wrong : made);
}

int main(int argc, char **argv) {
  setvbuf(stdout, nullptr, _IOLBF, 0); // each line as it is printed, into a pipe too
  if (argc < 4 || argc > 5 || !fs::is_regular_file(argv[3])) {
    fprintf(stderr, "usage: actions <new folder> <python> <sample.rar> [<stock 7-Zip>]\n");
    return 2;
  }
  try {
    work = fs::absolute(argv[1]);
    python = argv[2];
    sample = fs::absolute(argv[3]);
    sevenzip = argc > 4 ? argv[4] : "";
    if (!fs::create_directory(work)) {
      fprintf(stderr, "actions: %s exists; give it a new folder\n", argv[1]);
      return 2;
    }
    fs::create_directory(work / "tmp"); // the core's temporary folders, where leftovers() looks
    setenv("TMPDIR", (work / "tmp").c_str(), 1);
    setenv("ZPF_KV_FILE", (work / "7zpfm.conf").c_str(), 1); // never the user's settings, when run alone too
#ifdef __APPLE__
    setenv("ZPF_SCRATCH_ROOT", (work / "scratch-root").c_str(), 1); // a client's scratch store; the checks give theirs
#else
    setenv("HOME", (work / "home").c_str(), 1); // the desktop's files of this user go there, never the user's own
    for (const char *v : {"XDG_DATA_HOME", "XDG_CONFIG_HOME", "XDG_CACHE_HOME", "XDG_STATE_HOME"})
      unsetenv(v);
#endif
    settings_corrupt(); // these two fork: first, before anything here starts a thread or reads settings
    hostile();
    files_at_start = open_files();
    void (*checks[])() = {[] { for (const char *f : {"7z", "zip", "tar"}) navigate(f); },
                          nested, flat, sort,
                          [] { for (const char *f : {"7z", "zip", "tar", "wim", "gzip", "bzip2", "xz"}) add_run(f); },
                          [] { encrypt("7z"); }, [] { encrypt("zip"); },
                          volumes, update_mode, delete_after, extract_run, replace, elim_dup, multi, cancel_keeps,
                          test_run, hashes, [] { change("7z"); }, [] { change("zip"); }, edit, comment, rar,
                          copy_move, move_partial, self_folder, move_out, disk_changes, delete_permanent,
                          split_combine, links, confined, open_ask, quarantine, names_bytes, paths_long,
                          transfer_ask, flat_transfer, mutate_move, archive_transfer, scratch_copy, extract_into,
                          add_links, hash_merge, scratch_store, nested_keep, link_path, choices, places, columns,
                          settings_store, desktop,
                          command_line, desktop_selection, naming, add_fields, memory_request, password_retry,
                          add_dialog, add_checks, add_options, extract_dialog, replace_question, selection,
                          command_gates, menus, plans, start_plan,
                          archive_views, archive_identity, open_decisions, programs,
                          path_opening, routes, history_visits, leave_levels, metadata, link_dialog, tree_view,
                          options_rules, associations, parts_and_places, scratch_list, drops,
                          core_facts, linux_files, linux_system,
                          after_changes};
    for (auto check : checks) {
      check();
      watch();
    }
    row("ZPF.RESOURCES.DESCRIPTORS", "after each check, as many files open as at the start", descriptors);
    row("ZPF.RESOURCES.TEMP_FILES", "after each check, no temporary item left", temporary);
  } catch (const std::exception &e) {
    fprintf(stderr, "actions stopped: %s\n", e.what());
    return 2;
  }
  return failures != 0;
}
