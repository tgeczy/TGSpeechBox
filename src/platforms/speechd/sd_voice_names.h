/*
TGSpeechBox — the names the Speech Dispatcher module gives its voices.
Copyright 2025-2026 Tamas Geczy.
Licensed under the MIT License. See LICENSE for details.
*/

#ifndef TGSB_SD_VOICE_NAMES_H
#define TGSB_SD_VOICE_NAMES_H

#include <cctype>
#include <string>

namespace tgsb_sd {

// Every voice is offered in every language, so each name the module lists
// carries its language: "Benjamin [es-MX]", "Beth (profile) [hu]".
//
// The names used to be the same in every language ("Benjamin" once per
// language, U.S. English first).  Orca keeps a voice as a name with a
// language, and finds it again by the name: its Preferences dialog, and in
// some versions the voice it sets while speaking, took the first
// "Benjamin" in the list, which was the English one, and the language went
// back to U.S. English whenever the voice was changed (#229).
//
// The plain name is still taken (SET synthesis_voice=Benjamin), so settings
// saved before this keep working: it chooses the voice and leaves the
// language as it is.  The language part of a listed name chooses nothing
// either: Orca sets the language itself, before the voice
// (tests/test_linux_speechd_module.py, tests/cpp/test_sd_voice_names.cpp).

// The name listed for a voice in a language.  `lang` is as it is listed,
// "es-MX" or "hu".
inline std::string sdListedVoiceName(const std::string& voice, const std::string& lang) {
  return voice + " [" + lang + "]";
}

// The language tag as the voice list writes it: the region in capitals
// ("es-mx" -> "es-MX"), as Orca writes its locales, so its own default
// entry and ours are one language and not two.
inline std::string sdListedLanguage(std::string tag) {
  const auto dash = tag.find('-');
  if (dash != std::string::npos) {
    for (size_t i = dash + 1; i < tag.size(); ++i)
      tag[i] = static_cast<char>(std::toupper(static_cast<unsigned char>(tag[i])));
  }
  return tag;
}

// The voice a requested name means, without the language part and without
// " (profile)": "Benjamin [es-MX]" -> "Benjamin", "Beth (profile) [hu]" ->
// "Beth", "Benjamin" -> "Benjamin".  `isProfile` says whether it was listed
// as a profile.
inline std::string sdVoiceBaseName(std::string name, bool* isProfile = nullptr) {
  // Trailing spaces, then a trailing "[...]" with no "[" inside it.
  while (!name.empty() && name.back() == ' ') name.pop_back();
  if (!name.empty() && name.back() == ']') {
    const auto open = name.rfind('[');
    if (open != std::string::npos && open > 0 && name[open - 1] == ' ') {
      name.erase(open - 1);
      while (!name.empty() && name.back() == ' ') name.pop_back();
    }
  }
  static const std::string kProfile = " (profile)";
  bool profile = false;
  if (name.size() > kProfile.size() &&
      name.compare(name.size() - kProfile.size(), kProfile.size(), kProfile) == 0) {
    name.erase(name.size() - kProfile.size());
    profile = true;
  }
  if (isProfile) *isProfile = profile;
  return name;
}

}  // namespace tgsb_sd

#endif
