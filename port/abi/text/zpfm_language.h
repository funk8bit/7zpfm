#ifndef ZPFM_LANGUAGE_H
#define ZPFM_LANGUAGE_H
#include "../zpfm.h"
#include "zpfm_text.h"
#ifdef __cplusplus
extern "C" {
#endif
/* The user interface's language, as upstream's LangUtils and LangPage choose
   and list it, for every frontend. A catalogue is a TS file a frontend ships
   as 7zpfm_<id>.ts (port/i18n); the core reads it, so every frontend finds
   the same translations in it. These functions allocate only what they
   return and throw nothing. */
#define ZPF_LANGUAGE_ABI_VERSION INT64_C(1)
int64_t zpf_language_abi_version(void);

/* An id is at most this many bytes, with its NUL. */
#define ZPF_LANGUAGE_ID_SIZE 32

typedef struct ZpfCatalogue ZpfCatalogue;
/* Reads a catalogue from size bytes of TS XML (at most 16 MiB). It
   translates each message with a finished translation (one with no type
   attribute), no plural forms and no disambiguating comment; a translation
   whose placeholders (%1, %2... and {0}, {1}...) are not its source's is left
   out, so the source shows and no argument is hidden. Returns ZPFM_OK with
   *out, ZPFM_ERR_DATA for data that is not such a catalogue (not UTF-8 or
   not well-formed XML, another root, a DOCTYPE other than TS's, an entity
   declaration, one message given two translations, or more than 16 MiB),
   ZPFM_ERR_NO_MEM or ZPFM_ERR_INVALID_ARG. */
int64_t zpf_catalogue_open(const char *data, int64_t size, ZpfCatalogue **out);
void zpf_catalogue_close(ZpfCatalogue *);
/* The language its TS root names ("" when it names none), and the number of
   messages it translates. */
const char *zpf_catalogue_language(const ZpfCatalogue *);
int64_t zpf_catalogue_count(const ZpfCatalogue *);
/* The translation of source in context (UTF-8), or NULL when it has none.
   Valid while the catalogue is open. A catalogue never changes once read:
   any thread may call. */
const char *zpf_catalogue_text(const ZpfCatalogue *, const char *context, const char *source);
/* The catalogue the core's own text uses (upstream's messages for
   extraction, copies and archive updates, units and the system's reasons
   inside them), in context "7zpfm": set at startup once the language is
   loaded; NULL gives English. The core keeps its own reference, so the
   caller may close the catalogue. Any thread may use the core meanwhile. */
void zpf_language_install(const ZpfCatalogue *);

/* Gives catalogue id's bytes (7zpfm_<id>.ts): ZPFM_OK with *data and *size,
   which stay valid until the next call or until the function that called
   returns (the core reads them at once); ZPFM_ERR_NOT_FOUND when there is
   none; or the reason it cannot be read (ZPFM_ERR_ACCESS, ZPFM_ERR_IO,
   ZPFM_ERR_NO_MEM...). It must not throw. */
typedef int64_t (*ZpfCatalogueRead)(void *user, const char *id, const char **data, int64_t *size);

typedef struct ZpfLanguageRequest {
  int64_t struct_size;
  /* The Lang setting: the result of reading it (ZPFM_OK, ZPFM_ERR_NOT_FOUND
     when none is saved, or why it cannot be read) and, with ZPFM_OK, its
     value: "" for the system's language, "en" for English, else an id. A
     value that is not UTF-8 cannot be read either. */
  int64_t setting_result;
  const char *setting;
  /* The system's languages, most preferred first, as BCP 47 tags or locale
     names ("pt-BR", "zh_TW.UTF-8"). */
  const char *const *system;
  int64_t system_count;
  /* The ids of the catalogues the frontend has, and how to read one. */
  const char *const *available;
  int64_t available_count;
  ZpfCatalogueRead read;
  void *user;
} ZpfLanguageRequest;

typedef struct ZpfLanguageLoad {
  int64_t struct_size;
  /* The catalogue that loaded (the caller closes it), NULL for English, and
     its language: the one its TS root names, else its id; "en" for
     English. */
  ZpfCatalogue *catalogue;
  char language[ZPF_LANGUAGE_ID_SIZE];
  /* The first catalogue tried that is there but could not be loaded: its id
     ("" when none) and why (ZPFM_ERR_DATA for one that is not a catalogue or
     translates nothing, ZPFM_ERR_NO_MEM, or the read's reason). */
  char failed[ZPF_LANGUAGE_ID_SIZE];
  int64_t failure;
} ZpfLanguageLoad;
/* Loads the language. As upstream's ReloadLang: the saved one, and with
   none saved, or one that cannot be read (upstream then reads no Lang), the
   system's; a saved language without a catalogue is English. 7zpfm's
   platforms give several system languages, most preferred first: each is
   tried in turn (Windows gives upstream one). A language is tried as its
   catalogue and then its more general forms (fr_CA, then fr), as upstream
   tries a sub-language's file and then its language's; Chinese takes the
   script's catalogue (zh_Hans, or zh_Hant for Taiwan, Hong Kong and Macao)
   and Portuguese pt_BR (pt_PT outside Brazil). English ends the search. A
   catalogue that is there but cannot be loaded, or translates nothing, is
   passed over. Install the catalogue with zpf_language_install. Returns
   ZPFM_OK (English included), ZPFM_ERR_NO_MEM (in English, out->failure
   saying so) or ZPFM_ERR_INVALID_ARG. */
int64_t zpf_language_load(const ZpfLanguageRequest *, ZpfLanguageLoad *out);
/* Upstream's "Error in Lang file" for a load whose catalogue could not be
   loaded (out->failed): part 0 the title, part 1 the catalogue's file and,
   on the next line, the reason. Empty (1 byte) when nothing failed. Buffer
   convention as zpfm_text.h. */
int64_t zpf_language_load_error_text(const ZpfLanguageLoad *, int64_t part, ZpfTextLookup, void *, char *,
    int64_t);

typedef struct ZpfLanguageList ZpfLanguageList;
/* The Language page's list, as upstream's LangPage: "Automatic (system
   locale)" (value "", 7zpfm's own), English ("English : English" in every
   language, marked "---"; value "en"), then each catalogue that loads, as
   "<English name> : <native name>" (its id when the core does not know the
   language), sorted by name ignoring case, and marked "***" when it is the
   catalogue the automatic choice takes and "+++" when it is another form of
   that language. It reads every catalogue, as upstream's page opens every
   language file. Returns ZPFM_OK with *out, ZPFM_ERR_NO_MEM or
   ZPFM_ERR_INVALID_ARG. */
int64_t zpf_language_list_open(const ZpfLanguageRequest *, ZpfLanguageList **out);
void zpf_language_list_close(ZpfLanguageList *);
int64_t zpf_language_list_count(const ZpfLanguageList *);
/* The entry the saved value selects: the automatic one when none is saved
   or it cannot be read, English for a language no entry has, as upstream's
   page. */
int64_t zpf_language_list_selected(const ZpfLanguageList *);
/* Entry index's value (what Lang is set to) and its label in the lookup's
   words; buffer convention as zpfm_text.h. */
int64_t zpf_language_list_value(const ZpfLanguageList *, int64_t index, char *, int64_t);
int64_t zpf_language_list_label(const ZpfLanguageList *, int64_t index, ZpfTextLookup, void *, char *,
    int64_t);
/* What the page says of entry index, as upstream's ShowLangInfo: "<id> :
   <n> / <N> = <percent>%", where N is the number of messages of the English
   template (catalogue "en", read through the request; the line has no N
   without it) and n those the catalogue translates, the template's and its
   own; then how the catalogue was made, from its provenance comment; then
   "------ Missing lines: <count> :" with the template's messages it does not
   translate and "------ Extra lines: <count> :" with its own the template
   does not have, each as "<context> : <source>", the first 50 of each.
   English is "en : N / N = 100%"; the automatic entry says what the language
   it takes says. Buffer convention as zpfm_text.h. */
int64_t zpf_language_list_info(const ZpfLanguageList *, int64_t index, ZpfTextLookup, void *, char *,
    int64_t);
/* Upstream's "Error in Lang file" for the catalogues that did not load: part
   0 the title, part 1 their files separated by spaces, as upstream names
   them. Empty (1 byte) when every one loaded. */
int64_t zpf_language_list_error_text(const ZpfLanguageList *, int64_t part, ZpfTextLookup, void *, char *,
    int64_t);
/* The user's languages from the environment, most preferred first, as
   gettext reads them on Linux (a frontend on macOS asks the system): the
   locale is the first of LC_ALL, LC_MESSAGES and LANG that is set; LANGUAGE's
   list when it is set and the locale is neither C nor POSIX, else the
   locale; for ZpfLanguageRequest's system. Written NUL after NUL with a final NUL; returns the bytes needed,
   *count the languages. */
int64_t zpf_system_languages(char *out, int64_t capacity, int64_t *count);
#ifdef __cplusplus
}
#endif
#endif
