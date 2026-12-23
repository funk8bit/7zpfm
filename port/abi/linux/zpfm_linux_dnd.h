#ifndef ZPFM_LINUX_DND_H
#define ZPFM_LINUX_DND_H
#include "../zpfm.h"
#include "../text/zpfm_text.h"
#ifdef __cplusplus
extern "C" {
#endif
/* Internal static flat-C component of the Linux build only; the dynamic ABI
   is unchanged. */
/* Files on the Linux clipboard and in drags, in the formats file managers
   read and write: text/uri-list (RFC 2483: one file URL a line, CR LF, lines
   starting '#' are comments), KDE's cut marker and GNOME's copied-files list
   (its first line "copy" or "cut", then a URL a line). A path is bytes:
   every byte but the unreserved and '/' is percent-encoded. */
#define ZPF_DND_ABI_VERSION INT64_C(1)
#define ZPF_FILE_LIST_URIS INT64_C(1)    /* text/uri-list */
#define ZPF_FILE_LIST_KDE_CUT INT64_C(2) /* application/x-kde-cutselection: "1" cut, "0" copy */
#define ZPF_FILE_LIST_GNOME INT64_C(3)   /* x-special/gnome-copied-files */
int64_t zpf_dnd_abi_version(void);
/* The MIME type of a format above; NULL for another value. */
const char *zpf_file_list_format(int64_t format);
/* paths (absolute) in format, cut or copied: the bytes, without a NUL
   (returns their number; written when capacity holds them). */
int64_t zpf_file_list_encode(int64_t format, const char *const *paths, int64_t count, int64_t cut, char *out,
    int64_t capacity);
/* What another program offers, each format's bytes (data NULL: not
   offered): the files and whether they were cut. Each must be a local file
   URL (file:, no host but localhost, no query or fragment, no NUL), the
   formats must name the same files and agree on a cut, and at least one
   file must be named. A '/' ending a path goes, as a folder's URL may end in
   one; a path is never cleaned otherwise ("a/link/../b" names what the
   kernel finds). URLs are read tolerantly: a '%' that does not start an
   escape is itself, as Qt's QUrl reads it. Returns ZPFM_OK with *out set
   (the caller's to free), a refusal below (*out NULL), or an engine
   result. */
#define ZPF_FILE_LIST_NONE INT64_C(1)        /* no file named */
#define ZPF_FILE_LIST_OPERATION INT64_C(2)   /* GNOME's first line not copy or cut */
#define ZPF_FILE_LIST_CONFLICT INT64_C(3)    /* the formats name other files */
#define ZPF_FILE_LIST_MARKER INT64_C(4)      /* KDE's marker not 0 or 1 */
#define ZPF_FILE_LIST_CUTS INT64_C(5)        /* the markers disagree */
#define ZPF_FILE_LIST_REMOTE INT64_C(6)      /* a URL that is not a local file */
#define ZPF_FILE_LIST_INVALID INT64_C(7)     /* a URL that cannot be read, or a NUL in it */
typedef struct ZpfFileList ZpfFileList;
int64_t zpf_file_list_decode(const char *uris, int64_t uris_size, const char *gnome, int64_t gnome_size,
    const char *kde_cut, int64_t kde_cut_size, ZpfFileList **out);
int64_t zpf_file_list_count(const ZpfFileList *list);
/* A file's path, valid until the list is freed; NULL past the end. */
const char *zpf_file_list_path(const ZpfFileList *list, int64_t index);
int64_t zpf_file_list_cut(const ZpfFileList *list);
void zpf_file_list_free(ZpfFileList *list);
/* A refusal's text, in the lookup's words. */
int64_t zpf_file_list_refusal_text(int64_t refusal, ZpfTextLookup lookup, void *user, char *out,
    int64_t capacity);

/* KDE's deferred drag of archive items (Ark's protocol): the drag offers
   the session bus name and an object path of 7zpfm's in two formats; the
   program the items are dropped on calls the object's method with its
   folder, and 7zpfm extracts there. Each toolkit holds the bus object; the
   rules are here. A request is used once and lasts ZPF_ARK_LIFETIME_MS. */
#define ZPF_ARK_SERVICE_FORMAT "application/x-kde-ark-dndextract-service"
#define ZPF_ARK_PATH_FORMAT "application/x-kde-ark-dndextract-path"
#define ZPF_ARK_INTERFACE "org.kde.ark.DndExtract"
#define ZPF_ARK_METHOD "extractSelectedFilesTo"
#define ZPF_ARK_LIFETIME_MS INT64_C(300000)
typedef struct ZpfArkRequest {
  int64_t struct_size;
  int64_t used;  /* nonzero once a folder was taken */
  char path[64]; /* the object path, /org/7zpfm/drag/d<32 hex digits> */
} ZpfArkRequest;
/* A new request with an object path of its own. */
int64_t zpf_ark_request_begin(ZpfArkRequest *request);
/* A call of the method with destination (an absolute path, or a local file
   URL): with busy nonzero another extraction runs. Returns ZPFM_OK with the
   folder, resolved, in folder (PATH_MAX + 1 bytes is enough; longer is
   NAME_TOO_LONG), the request then used; a refusal below; or an engine
   result. */
#define ZPF_ARK_BUSY INT64_C(1)    /* "An extraction is already in progress" */
#define ZPF_ARK_USED INT64_C(2)    /* "Drag already consumed" */
#define ZPF_ARK_FOLDER INT64_C(3)  /* not an existing local folder */
int64_t zpf_ark_request_take(ZpfArkRequest *request, int64_t busy, const char *destination, char *folder,
    int64_t capacity);
/* A refusal's text, the bus error's message, in the lookup's words. */
int64_t zpf_ark_refusal_text(int64_t refusal, ZpfTextLookup lookup, void *user, char *out, int64_t capacity);
#ifdef __cplusplus
}
#endif
#endif
