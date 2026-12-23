# Shared Linux/macOS translations

Both supported backends use the same translator-provided
`port/i18n/7zpfm_<locale>.ts` files, and ship them as they are: compiled into
the Linux executable, in the macOS bundle's Resources. The core reads them
(`port/abi/text/zpfm_language.h`, `port/core/models/language_zpfm.cpp`) for every
frontend: Qt's translator, Swift's lookups and the core's own messages find the
same translations, as a GTK frontend would. Translation identity is exact
context/source; matching English words in different contexts do not
automatically share a translation. Native `L`, `LD`, `LE`, `LM` and `LS`
helpers preserve the shared contexts and adapt mnemonic display where needed.
The reader leaves out unfinished, plural and disambiguated entries (the
contract has no plural or disambiguated ones), and a translation whose
placeholders (`%1`, `{0}`) differ from its source's, so the source shows and no
argument is hidden. A catalogue that is not well-formed UTF-8 XML, declares a
DOCTYPE other than TS's or an entity, gives one message two translations, is
over 16 MiB or translates nothing does not load.
Eleven assistant-authored machine translation catalogues accompany English:

| Language | Catalogue locale |
| --- | --- |
| Arabic | `ar` |
| Spanish | `es` |
| German | `de` |
| Italian | `it` |
| French | `fr` |
| Japanese | `ja` |
| Korean | `ko` |
| Simplified Chinese | `zh_Hans` |
| Traditional Chinese | `zh_Hant` |
| Brazilian Portuguese | `pt_BR` |
| European Portuguese | `pt_PT` |

Each covers all 1,283 messages in the shared English contract. Catalogue metadata
records their machine translation provenance; they have not had human linguistic
review. The current contract has no plural entries.

The core chooses the language as upstream's LangUtils does: the saved one, and
with none saved, or one that cannot be read, the system's. Linux and macOS give
several preferred languages, which are tried in turn (Windows gives upstream
one). Chinese script identifiers take precedence; Chinese regional locales
select Simplified except Taiwan, Hong Kong and Macao, which select Traditional.
Portuguese defaults to Brazilian for a bare `pt` or Brazil and European for
other regions. Arabic is the one right-to-left language: its regional forms
(`ar_EG`, `ar-SA`) take `ar`. Regional forms of the other supplied languages fall back to
their language catalogue, as upstream falls back from a sub-language's file.
The Language page lists them as upstream's LangPage: "Automatic (system
locale)" (7zpfm's own), "English : English", then each language by its English
and native names (untranslated, as each language names itself), the one the
automatic choice takes marked `***` and its other forms `+++`; a saved language
without a catalogue selects English. A catalogue that is there but does not
load is named in upstream's "Error in Lang file", on the Language page and at
startup. Selection is saved and takes effect after restarting the application.
The Qt frontend maps its standard application buttons to the shared catalogue.
Other toolkit text, including file dialogs, uses the matching Qt installation's
`qtbase` resources; install the distribution's Qt translation package alongside
its runtime libraries. macOS system controls follow the system language.

Source extraction retains two reviewable outputs: `extract.py` produces
`7zpfm_en.ts`/PO from resources, Qt and marked core sources; `extract_native.py`
produces `native_en.ts` from explicit Swift lookups. `catalogue.py merge` now
creates **merged_en.ts**, the single English template for translators and product
builds. `catalogue-manifest.json` identifies this contract and each supplied
translation on either platform. The shared `Lang` preference is not cross-machine syncing.

Review tools:

- `extract.py --check` and `extract_native.py --check`: generated-template freshness.
- `catalogue.py quality CATALOG`: every message translated, placeholders, mnemonic
  and literal ampersand counts, rich-text tags, whitespace/newlines and unwanted
  direction-control characters. All translated plural forms are checked when
  present; this does not establish a language's grammatical plural rules.

Native-only keys are not necessarily platform-specific; compare lookup contexts and
preserve placeholders and literal data.

## Catalogue identity

`python3 port/i18n/catalogue.py merge --check` checks the merged template.
`python3 port/i18n/catalogue.py manifest --check` checks semantic identities.
Product builds generate a manifest alongside the TS resources; it separates
semantic catalogue identity from exact packaged artifact hashes. Compare manifests
with `catalogue.py compare`. Adopt updated metadata explicitly with the tool's
adoption command after reviewing source changes; do not silently relabel stale
translations. Run `catalogue.py --help` for the complete command interface.

The build refuses a stale merged template or manifest. After changing source
text or translations, regenerate them as
[Building 7zpfm](../../docs/build.md#translation-catalogues) describes.

## Layout direction

Both frontends select layout direction from the language of the catalogue that
actually loads. A missing, empty or invalid catalogue falls back to English and
left-to-right layout. Changing `Lang` still takes effect after restart. The Qt
adapter also selects its framework catalogue from the loaded application language.
AppKit's `NativeApplication` supplies the shared catalogue direction to new views;
this does not change the user's system language or global preferences.

Native leading/trailing constraints mirror the controls. The port also mirrors
its manually drawn file layouts and dialog geometry, including where clicks land,
horizontal arrow navigation and scrolling. Filesystem/model strings remain literal.
Paths, commands and numeric data use a left-to-right paragraph base with normal
Unicode shaping of right-to-left runs. Qt file cells, the Properties values and
the literal combo boxes use presentation-only Unicode isolates in the paint
option (`literal_combo.h`); these are never stored in the model or copied as
part of a filename. Qt's information labels of names and paths (Copy's,
Combine's) paint on a left-to-right base whatever their first letter. AppKit
file cells and data fields use paragraph direction without extra bytes; GTK's
list cells, the Properties values and the status bar are left-to-right labels
with mirrored alignment (`zpfDataLabel`), as Pango otherwise gives text
without a letter of its own ("4 096", a date) the window's direction.
AppKit takes text's natural direction (a label's natural alignment) from the
bundle's localization, not from `NativeApplication`'s direction:
`NativeApplication` also gives the catalogue's direction as the application's
default writing direction, so a caption wider than its words sits at the
window's leading edge.

Data the core places among translated words (a window title's path, the
replace question's time, the free-space line's and the memory question's
sizes, Add's question's archive) is isolated left to right (U+2066 …
U+2069) when the words are right to left (`zpf::isolated`, `zpf::filled` in
`core/models/text.hpp`), and a line that then begins with data begins with a
right-to-left mark (U+200F), as Pango takes a line's direction from its first
letter, isolated ones included. Left-to-right words are left as they are, so
English text is unchanged. Benchmark's memory label isolates its sizes after
its caption in Qt and AppKit the same way. GTK ellipsizes column captions at
their end, as it otherwise cuts one wider than its column at its start right
to left. Before Qt 6.11, which shapes them whole, Qt draws an underlined
mnemonic's letter apart from the letters it joins (Qt 6.2.4); right to left
the Qt frontend hides mnemonics' underlines there (`widget_localisation.h`),
as Windows hides them until Alt is pressed, the keys still acting. Qt's own
folder chooser shows its "Look in" path with its leading '/' at its right end
right to left: the chooser is Qt's, its path box not 7zpfm's to set.

With the shipped Arabic catalogue, every window and dialog is laid out right to
left, under the same layout rules as English. Qt's splitters mirror their
widgets a pixel too far right; the Qt frontend moves each back
(`widget_localisation.h`).
