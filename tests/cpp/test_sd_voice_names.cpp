// The Speech Dispatcher module's voice names carry their language (#229).
//
// The module offers every voice in every language.  With the same name in
// each, Orca found "Benjamin" by its name, took the first one in the list,
// the U.S. English one, and the language went back to U.S. English whenever
// the voice was changed.  These hold the naming rules themselves, on every
// platform; tests/test_linux_speechd_module.py drives the built module.

#include <set>
#include <string>
#include <vector>

#include "doctest.h"

#include "platforms/speechd/sd_voice_names.h"

using tgsb_sd::sdListedLanguage;
using tgsb_sd::sdListedVoiceName;
using tgsb_sd::sdVoiceBaseName;

TEST_CASE("sdListedVoiceName: one name per voice and language, so no two languages share one") {
    const std::vector<std::string> voices = {"Adam", "Benjamin", "Caleb"};
    const std::vector<std::string> langs = {"en-US", "es-MX", "es-ES", "hu", "pt-BR"};
    std::set<std::string> names;
    for (const auto& v : voices)
        for (const auto& l : langs)
            names.insert(sdListedVoiceName(v, l));
    CHECK(names.size() == voices.size() * langs.size());
    CHECK(sdListedVoiceName("Benjamin", "es-MX") == "Benjamin [es-MX]");
    CHECK(sdListedVoiceName("Beth (profile)", "hu") == "Beth (profile) [hu]");
}

TEST_CASE("sdListedLanguage: the region in capitals, as Orca writes its locales") {
    CHECK(sdListedLanguage("es-mx") == "es-MX");
    CHECK(sdListedLanguage("en-us") == "en-US");
    CHECK(sdListedLanguage("pt-br") == "pt-BR");
    CHECK(sdListedLanguage("hu") == "hu");
}

TEST_CASE("sdVoiceBaseName: a listed name is the voice it was made from") {
    bool profile = true;
    CHECK(sdVoiceBaseName("Benjamin [es-MX]", &profile) == "Benjamin");
    CHECK_FALSE(profile);
    CHECK(sdVoiceBaseName("Beth (profile) [hu]", &profile) == "Beth");
    CHECK(profile);
    CHECK(sdVoiceBaseName("Benjamin [en-US]  ") == "Benjamin");
}

TEST_CASE("sdVoiceBaseName: the plain names saved before #229 still mean their voice") {
    bool profile = true;
    CHECK(sdVoiceBaseName("Benjamin", &profile) == "Benjamin");
    CHECK_FALSE(profile);
    CHECK(sdVoiceBaseName("Beth (profile)", &profile) == "Beth");
    CHECK(profile);
    CHECK(sdVoiceBaseName("Beth", &profile) == "Beth");
    CHECK_FALSE(profile);
}

TEST_CASE("sdVoiceBaseName: brackets that are part of a name are not a language") {
    // Only " [...]" at the very end is the language part.
    CHECK(sdVoiceBaseName("[weird]") == "[weird]");
    CHECK(sdVoiceBaseName("My [voice] two") == "My [voice] two");
    CHECK(sdVoiceBaseName("Robot[x]") == "Robot[x]");
    CHECK(sdVoiceBaseName("") == "");
}
