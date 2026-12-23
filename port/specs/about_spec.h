// UI-independent About content. No engine or toolkit types cross this contract.
// ZPF_TEXT marks the words the catalogues translate (port/i18n/extract.py).
#pragma once
#ifndef ZPF_TEXT
#define ZPF_TEXT(source) source
#endif
namespace zpf_about {
inline constexpr const char *title = ZPF_TEXT("About 7zpfm");
// 7zpfm's own version: About shows it and --version says it.
inline constexpr const char *productVersion = "1.0";
inline constexpr const char *product = ZPF_TEXT("7zpfm - portable 7-Zip file manager. 7zpfm code Copyright (c) 2026 Richard Lawrence");
inline constexpr const char *copyright = "Copyright (c) 1999-2026 Igor Pavlov";
inline constexpr const char *info = ZPF_TEXT("7-Zip is free software");
inline constexpr const char *licenceInfo = ZPF_TEXT("7zpfm uses 7-Zip under LGPL-2.1-or-later, with BSD parts and the unRAR restriction. See Licences for the full texts.");
inline constexpr const char *homepage = "https://www.7-zip.org/";
inline constexpr const char *github = "https://github.com/funk8bit/7zpfm";
inline constexpr const char *files[] = {"License.txt", "copying.txt", "unRarLicense.txt"};
inline constexpr const char *tabs[] = {ZPF_TEXT("7-Zip notices"), ZPF_TEXT("GNU LGPL 2.1"), ZPF_TEXT("unRAR licence")};
}
