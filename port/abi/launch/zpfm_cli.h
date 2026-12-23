#ifndef ZPFM_CLI_H
#define ZPFM_CLI_H
#include "../zpfm.h"
#include "../text/zpfm_text.h"
#ifdef __cplusplus
extern "C" {
#endif
/* Internal static flat-C component; the dynamic ABI is unchanged. */
/* The product's command line, as every frontend reads it:
     [[--] PATH]                     the file manager, PATH opened in the first
                                     panel (a missing tail opens the nearest
                                     folder); "--" guards a path starting '-'
                                     and may end the line (a desktop launcher
                                     without a document)
     --help | -h                     the usage text, on standard output
     --version                       7zpfm's version, the engine's and the
                                     format count
     --reset-settings local|shared|all
     --desktop-action ACTION -- PATH...   a file manager's action (Linux)
     --install-dolphin-menu | --remove-dolphin-menu   (Linux)
   Off Linux the two Linux modes are unknown arguments, and the usage text
   leaves them out.
   The modes are mutually exclusive. A frontend's own options (a developer
   build's engine path, test probes) are offered to its callback first. */
#define ZPF_CLI_ABI_VERSION INT64_C(1)
/* Modes. */
#define ZPF_CLI_WINDOW INT64_C(0)
#define ZPF_CLI_HELP INT64_C(1)
#define ZPF_CLI_VERSION INT64_C(2)
#define ZPF_CLI_RESET INT64_C(3)
#define ZPF_CLI_DESKTOP_ACTION INT64_C(4)
#define ZPF_CLI_MENU_INSTALL INT64_C(5)
#define ZPF_CLI_MENU_REMOVE INT64_C(6)
/* Errors: what the command line has to say (zpf_cli_text). */
#define ZPF_CLI_OK INT64_C(0)
#define ZPF_CLI_ERR_USAGE INT64_C(1)         /* the usage text alone */
#define ZPF_CLI_ERR_UNKNOWN INT64_C(2)       /* "unknown argument '…'", then the usage */
#define ZPF_CLI_ERR_MODES INT64_C(3)         /* "modes are mutually exclusive" */
#define ZPF_CLI_ERR_DESKTOP_PATHS INT64_C(4) /* --desktop-action without "-- PATH..." */
#define ZPF_CLI_ERR_OPTION INT64_C(5)        /* the frontend's callback refused; it says why */
typedef struct ZpfCli {
  int64_t struct_size;
  int64_t mode;        /* ZPF_CLI_WINDOW etc. */
  int64_t error;       /* ZPF_CLI_OK or ZPF_CLI_ERR_* */
  int64_t argument;    /* the argv index an error names; -1 */
  int64_t start_path;  /* argv index of the path to open; -1 */
  int64_t action;      /* argv index of --desktop-action's action; -1 */
  int64_t first_path;  /* argv index of its first path; the rest follow */
  int64_t reset_scope; /* 1 local, 2 shared, 3 all (zpfm_settings_reset) */
} ZpfCli;
/* A frontend's own option at argv[index]: returns the number of arguments it
   takes (1 or more), 0 when it is not the frontend's, or a negative value
   when it is refused (the frontend has said why). *mode is set nonzero for
   an option that is a mode of its own (a probe). */
typedef int64_t (*ZpfCliOption)(void *user, int64_t argc, const char *const *argv, int64_t index,
    int64_t *mode);
int64_t zpf_cli_abi_version(void);
/* Reads argv[1..argc). out->struct_size must be set. Returns ZPFM_OK with
   out filled (out->error may then be set: nothing runs but what the text
   says), or INVALID_ARG. */
int64_t zpf_cli_parse(int64_t argc, const char *const *argv, ZpfCliOption option, void *user, ZpfCli *out);
/* The lines an error says, each ending '\n', in the lookup's words: the
   message (after the program's name) and the usage text when the error asks
   for it. Text-result convention (zpfm_text.h). */
int64_t zpf_cli_text(const ZpfCli *cli, const char *const *argv, ZpfTextLookup lookup, void *user, char *out,
    int64_t capacity);
/* The usage text, each line ending '\n'. */
int64_t zpf_cli_usage_text(ZpfTextLookup lookup, void *user, char *out, int64_t capacity);
/* A file manager's selection for --desktop-action (as 7-Zip's shell
   extension takes Explorer's): ACTION one of open, add, quick_7z,
   quick_zip, extract, here, extract_to, test. Every path must be absolute
   (one that is not is refused as not local, whatever the working folder
   holds); Extract and Test leave out what has gone
   (zpf_desktop_selection_keeps); the rest must exist (a link counts), none
   twice, and for Open, Extract and Test none a special file (a named pipe,
   device or socket, which is no
   archive; Add lists one and leaves it out, as a paste does); Open takes
   one, which is not a folder (followed through a link), as upstream's
   shell extension offers Open. Paths of several folders are taken as
   upstream's shell extension hands them to CompressFiles, ExtractArchives
   and TestArchives, and Add (add, quick_7z, quick_zip) also takes one item
   named twice (upstream's Extract and Test refuse an archive path given
   twice): then ZPF_CLI_SELECTION_ITEMS, folder the first item's (Add's
   archive and Extract's output go there; for Test the folder above them
   all, which its items are named below), and each kept item goes to the
   action as its absolute path, zpf_cli_desktop_item's (zpfm_command_plan.h:
   Add's drop items, Extract's items). Each path is taken
   lexically, as given ("." and ".." parts and a trailing '/' cleaned away),
   and what is checked is the item that path names. Returns ZPF_CLI_SELECTION_OK, writing the
   folder they are in to folder (PATH_MAX + 1 bytes is enough; a longer one
   is ZPFM_ERR_NAME_TOO_LONG), or a refusal, with *index the path it names
   (-1 for none); a negative engine result otherwise. keep[i] is 0 for a
   path left out, else where the item's own name starts in paths[i] plus
   one: the name runs to the next '/' or to the end. */
#define ZPF_CLI_SELECTION_OK INT64_C(0)
#define ZPF_CLI_SELECTION_UNKNOWN INT64_C(1)   /* not one of the actions */
#define ZPF_CLI_SELECTION_GONE INT64_C(2)      /* nothing left: "Cannot find archive" */
#define ZPF_CLI_SELECTION_COUNT INT64_C(3)     /* none, or Open with several */
#define ZPF_CLI_SELECTION_NOT_LOCAL INT64_C(4) /* a path not absolute or not there */
#define ZPF_CLI_SELECTION_TWICE INT64_C(6)     /* one name twice */
#define ZPF_CLI_SELECTION_SPECIAL INT64_C(7)   /* a named pipe, device or socket */
#define ZPF_CLI_SELECTION_ITEMS INT64_C(8)     /* items of several folders; Add's, or one twice */
int64_t zpf_cli_desktop_selection(const char *action, const char *const *paths, int64_t count, int64_t *keep,
    int64_t *index, char *folder, int64_t capacity);
/* The item an absolute desktop path names, as zpf_cli_desktop_selection takes
   it: the path cleaned lexically ("/t/sub/../a.7z/" is "/t/a.7z"; "/" for
   none). INVALID_ARG for a path that is not absolute. Buffer convention
   (zpfm_text.h). */
int64_t zpf_cli_desktop_item(const char *path, char *out, int64_t capacity);
/* The archive types 7zpfm registers for and can be made their default, on
   every platform (specs/desktop_spec.h): upstream's System page rows, the
   extensions of 7z.dll's list in its order. index's MIME type (an
   application/x-7zpfm-* one where the shared MIME database has none), file
   extension and macOS type identifier (an org.7zpfm.* one where macOS
   declares none: the bundle imports it). Static strings; NULL past the end.
   zpf_desktop_archive_disk is 1 for a disk image, 0 for an archive,
   INVALID_ARG past the end. */
const char *zpf_desktop_archive_type(int64_t index);
const char *zpf_desktop_archive_extension(int64_t index);
const char *zpf_desktop_archive_uti(int64_t index);
int64_t zpf_desktop_archive_disk(int64_t index);
/* The archive type of an extension ("7z"); NULL for one not listed. */
const char *zpf_desktop_archive_type_for(const char *extension);
/* A refusal's text, naming path where it names one. */
int64_t zpf_cli_selection_text(int64_t refusal, const char *path, ZpfTextLookup lookup, void *user, char *out,
    int64_t capacity);
#ifdef __cplusplus
}
#endif
#endif
