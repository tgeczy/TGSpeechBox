/*
TGSpeechBox — Frontend public C API implementation.
Copyright 2025-2026 Tamas Geczy.
Licensed under the MIT License. See LICENSE for details.
*/

#include "frontend_handle.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <new>
#include <set>
#include <string>
#include <unordered_map>
#include <vector>

#include "utf8.h"
#include "yaml_export.h"
#include "text_parser.h"
#include "text_prepare.h"

// Helper to format a double with minimal precision (avoid "2.000000")
// Defined here (outside extern "C") to avoid C4190 warning about std::string.
static std::string formatDouble(double val, int precision = 2) {
  char buf[64];
  snprintf(buf, sizeof(buf), "%.*f", precision, val);
  // Trim trailing zeros after decimal point
  std::string s = buf;
  if (s.find('.') != std::string::npos) {
    size_t lastNonZero = s.find_last_not_of('0');
    if (lastNonZero != std::string::npos && s[lastNonZero] == '.') {
      // Keep at least one decimal (e.g., "2.0" not "2.")
      s = s.substr(0, lastNonZero + 2);
    } else if (lastNonZero != std::string::npos) {
      s = s.substr(0, lastNonZero + 1);
    }
  }
  return s;
}

extern "C" {

NVSP_FRONTEND_API nvspFrontend_handle_t nvspFrontend_create(const char* packDirUtf8) {
  using namespace nvsp_frontend;
  try {
    auto* h = new Handle();
    h->packDir = packDirUtf8 ? std::string(packDirUtf8) : std::string();
    h->lastError.clear();
    // Pre-reserve frame-trace capacity so synthesis never allocates.
    // 512 entries = ~30-50 word sentences; far more than real utterances need.
    h->frameTrace.reserve(512);
    // Pre-reserve pass-snapshot capacity. ~17 passes × 250 phonemes = 4250
    // comfortable upper bound; 4096 covers any realistic utterance.
    h->passSnapshots.reserve(4096);
    return reinterpret_cast<nvspFrontend_handle_t>(h);
  } catch (...) {
    return nullptr;
  }
}

NVSP_FRONTEND_API void nvspFrontend_destroy(nvspFrontend_handle_t handle) {
  using namespace nvsp_frontend;
  Handle* h = asHandle(handle);
  delete h;
}

NVSP_FRONTEND_API void nvspFrontend_setOverrideDirectory(
    nvspFrontend_handle_t handle, const char* overrideDirUtf8) {
  using namespace nvsp_frontend;
  Handle* h = asHandle(handle);
  if (!h) return;
  std::lock_guard<std::mutex> lock(h->mu);
  h->overrideDir = (overrideDirUtf8 && overrideDirUtf8[0])
      ? std::string(overrideDirUtf8) : std::string();
}

NVSP_FRONTEND_API void nvspFrontend_beginStream(nvspFrontend_handle_t handle) {
  using namespace nvsp_frontend;
  Handle* h = asHandle(handle);
  if (!h) return;
  std::lock_guard<std::mutex> lock(h->mu);
  h->streamHasSpeech = false;
  h->lastEndsVowelLike = false;
}

namespace {

// Size and write time of every file a pack load may read (the packs
// directory and the override directory's packs), folded into one number.
// A cached pack is reused only while this is unchanged, so YAML written by
// the settings panel, the phoneme editor or a voice-profile save is seen.
std::uint64_t packFilesStamp(const nvsp_frontend::Handle* h) {
  namespace fs = std::filesystem;
  std::uint64_t stamp = 1469598103934665603ull;  // FNV-1a
  auto mix = [&stamp](std::uint64_t v) {
    for (int i = 0; i < 8; ++i) {
      stamp ^= (v >> (i * 8)) & 0xff;
      stamp *= 1099511628211ull;
    }
  };
  auto walk = [&](const fs::path& root) {
    std::error_code ec;
    if (!fs::is_directory(root, ec)) return;
    for (fs::recursive_directory_iterator it(root, ec), end; !ec && it != end; it.increment(ec)) {
      std::error_code fec;
      if (!it->is_regular_file(fec)) continue;
      for (char c : nvsp_frontend::pathToUtf8(it->path())) mix(static_cast<unsigned char>(c));
      mix(static_cast<std::uint64_t>(it->file_size(fec)));
      mix(static_cast<std::uint64_t>(it->last_write_time(fec).time_since_epoch().count()));
    }
  };
  const fs::path base = nvsp_frontend::pathFromUtf8(h->packDir);
  std::error_code ec;
  walk(fs::exists(base / "phonemes.yaml", ec) ? base : base / "packs");
  if (!h->overrideDir.empty()) walk(nvsp_frontend::pathFromUtf8(h->overrideDir) / "packs");
  return stamp;
}

// Make `pack` the handle's pack for `lang`: what every language change does
// after the pack is in hand, loaded or taken from the cache.  `savedProfile`
// is the voice profile that was active, which survives a language change.
void adoptPack(nvsp_frontend::Handle* h, nvsp_frontend::PackSet&& pack, const std::string& lang,
               std::uint64_t stamp, const std::string& savedProfile) {
  using namespace nvsp_frontend;
  h->pack = std::move(pack);
  h->packLoaded = true;
  h->packStamp = stamp;
  h->packOwnProfile = h->pack.lang.voiceProfileName;
  if (!savedProfile.empty()) {
    h->pack.lang.voiceProfileName = savedProfile;
  }

  // Apply any settings that were set before the language was loaded.
  if (!h->pendingPitchMode.empty()) {
    h->pack.lang.legacyPitchMode = h->pendingPitchMode;
    h->pendingPitchMode.clear();
  }
  if (h->hasPendingInflectionScale) {
    h->pack.lang.legacyPitchInflectionScale = h->pendingInflectionScale;
    h->hasPendingInflectionScale = false;
  }

  // A language change starts a new stream: no segment boundary gap before
  // the first chunk in the new language.
  h->streamHasSpeech = false;
  h->lastEndsVowelLike = false;
  h->langTag = normalizeLangTag(lang);

  // Invalidate the data query cache: new language means new settings.
  h->dataCache.invalidate();
}

}  // namespace

NVSP_FRONTEND_API int nvspFrontend_setLanguageCached(nvspFrontend_handle_t handle, const char* langTagUtf8) {
  using namespace nvsp_frontend;
  Handle* h = asHandle(handle);
  if (!h) return 0;

  std::lock_guard<std::mutex> lock(h->mu);

  h->lastError.clear();
  const std::string lang = langTagUtf8 ? std::string(langTagUtf8) : std::string();
  const std::string key = normalizeLangTag(lang);
  const std::uint64_t stamp = packFilesStamp(h);

  if (h->packLoaded && key == h->langTag && h->packStamp == stamp) {
    h->streamHasSpeech = false;
    h->lastEndsVowelLike = false;
    return 1;
  }

  PackSet next;
  auto it = h->packCache.find(key);
  if (it != h->packCache.end() && it->second.stamp == stamp) {
    next = std::move(it->second.pack);
    h->packCache.erase(it);
  } else {
    if (it != h->packCache.end()) h->packCache.erase(it);
    std::string err;
    if (!loadPackSet(h->packDir, lang, next, err, h->overrideDir)) {
      setError(h, err.empty() ? "Failed to load pack set" : err);
      return 0;
    }
  }

  // Keep the pack being switched away from, under the stamp it was loaded at.
  const std::string savedProfile = h->pack.lang.voiceProfileName;
  if (h->packLoaded && !h->langTag.empty() && h->packStamp != 0) {
    Handle::CachedPack& slot = h->packCache[h->langTag];
    slot.pack = std::move(h->pack);
    slot.stamp = h->packStamp;
    // It is kept as its files gave it, not with the profile that was in use
    // while it was current: taken out again it must get the profile in use
    // then, as a load would, and none if the profile was turned off (#174).
    slot.pack.lang.voiceProfileName = h->packOwnProfile;
  }

  adoptPack(h, std::move(next), lang, stamp, savedProfile);
  return 1;
}

NVSP_FRONTEND_API int nvspFrontend_setLanguage(nvspFrontend_handle_t handle, const char* langTagUtf8) {
  using namespace nvsp_frontend;
  Handle* h = asHandle(handle);
  if (!h) return 0;

  std::lock_guard<std::mutex> lock(h->mu);

  h->lastError.clear();
  const std::string lang = langTagUtf8 ? std::string(langTagUtf8) : std::string();

  // A full load from the files, as always; the packs kept for
  // setLanguageCached are dropped with it, so a caller that reloads to see
  // new settings sees them everywhere.
  const std::uint64_t stamp = packFilesStamp(h);
  PackSet pack;
  std::string err;
  if (!loadPackSet(h->packDir, lang, pack, err, h->overrideDir)) {
    setError(h, err.empty() ? "Failed to load pack set" : err);
    return 0;
  }
  h->packCache.clear();
  const std::string savedProfile = h->pack.lang.voiceProfileName;  // a copy: adoptPack replaces h->pack
  adoptPack(h, std::move(pack), lang, stamp, savedProfile);
  return 1;
}

NVSP_FRONTEND_API int nvspFrontend_queueIPA(
  nvspFrontend_handle_t handle,
  const char* ipaUtf8,
  double speed,
  double basePitch,
  double inflection,
  const char* clauseTypeUtf8,
  int userIndexBase,
  nvspFrontend_FrameCallback cb,
  void* userData
) {
  using namespace nvsp_frontend;
  Handle* h = asHandle(handle);
  if (!h) return 0;

  std::lock_guard<std::mutex> lock(h->mu);
  h->lastError.clear();

  if (!h->packLoaded) {
    // Default to "default" language if the caller didn't call setLanguage.
    PackSet pack;
    std::string err;
    if (!loadPackSet(h->packDir, "default", pack, err, h->overrideDir)) {
      setError(h, err.empty() ? "No language loaded and default load failed" : err);
      return 0;
    }
    h->pack = std::move(pack);
    h->packLoaded = true;
    h->langTag = "default";
  }

  if (!ipaUtf8) ipaUtf8 = "";

  char clauseType = '.';
  if (clauseTypeUtf8 && clauseTypeUtf8[0]) {
    clauseType = clauseTypeUtf8[0];
  }

  std::vector<Token> tokens;
  std::string err;
  if (!convertIpaToTokens(h->pack, ipaUtf8, speed, basePitch, inflection, clauseType, tokens, err)) {
    setError(h, err.empty() ? "IPA conversion failed" : err);
    return 0;
  }

  // Determine whether this chunk starts/ends with a vowel-like phoneme.
  // We ignore silence/preStopGap tokens for this purpose.
  const Token* firstReal = nullptr;
  const Token* lastReal = nullptr;
  for (const Token& t : tokens) {
    if (!t.def || t.silence) continue;
    if (!firstReal) firstReal = &t;
    lastReal = &t;
  }

  auto isVowelLike = [](const Token& t) -> bool {
    if (!t.def) return false;
    const std::uint32_t f = t.def->flags;
    return (f & kIsVowel) || (f & kIsSemivowel);
  };

  auto isLiquidLike = [](const Token& t) -> bool {
    if (!t.def) return false;
    const std::uint32_t f = t.def->flags;
    return (f & kIsLiquid) || (f & kIsTap) || (f & kIsTrill);
  };

  const bool startsVowelLike = firstReal && isVowelLike(*firstReal);
  const bool startsLiquidLike = firstReal && isLiquidLike(*firstReal);
  const bool endsVowelLike = lastReal && isVowelLike(*lastReal);
  const bool hasRealPhoneme = (firstReal != nullptr);

  // Optional: insert a short silence between consecutive queueIPA calls.
  // This helps when callers stitch UI speech from multiple chunks.
  //
  // However, a boundary pause can create an audible "hole" in vowel-to-vowel
  // transitions (e.g. when a diphthong is split across chunks). To keep
  // diphthongs smooth while preserving consonant clarity, we suppress the
  // boundary gap when the previous chunk ended with a vowel/semivowel and
  // the next chunk starts with a vowel/semivowel.
  if (cb && h->streamHasSpeech && hasRealPhoneme) {
    const double gapMs = h->pack.lang.segmentBoundaryGapMs;
    const double fadeMs = h->pack.lang.segmentBoundaryFadeMs;
    if (gapMs > 0.0 || fadeMs > 0.0) {
      bool skip = false;
      if (h->pack.lang.segmentBoundarySkipVowelToVowel &&
          h->lastEndsVowelLike && startsVowelLike) {
        skip = true;
      }
      if (!skip && h->pack.lang.segmentBoundarySkipVowelToLiquid &&
          h->lastEndsVowelLike && startsLiquidLike) {
        skip = true;
      }
      if (!skip) {
        const double spd = (speed > 0.0) ? speed : 1.0;
        cb(userData, nullptr, gapMs / spd, fadeMs / spd, userIndexBase);
      }
    }
  }

  emitFrames(h->pack, tokens, userIndexBase, speed, &h->trajectoryState, cb, userData);
  if (hasRealPhoneme) {
    h->streamHasSpeech = true;
    h->lastEndsVowelLike = endsVowelLike;
  }
  return 1;
}

NVSP_FRONTEND_API int nvspFrontend_setVoiceProfile(nvspFrontend_handle_t handle, const char* profileNameUtf8) {
  using namespace nvsp_frontend;
  Handle* h = asHandle(handle);
  if (!h) return 0;

  std::lock_guard<std::mutex> lock(h->mu);
  h->lastError.clear();

  // Set the voice profile name in the language pack settings.
  // This will be used during the next queueIPA call.
  h->pack.lang.voiceProfileName = profileNameUtf8 ? std::string(profileNameUtf8) : std::string();
  return 1;
}

NVSP_FRONTEND_API const char* nvspFrontend_getVoiceProfile(nvspFrontend_handle_t handle) {
  using namespace nvsp_frontend;
  Handle* h = asHandle(handle);
  if (!h) return "";

  std::lock_guard<std::mutex> lock(h->mu);
  return h->pack.lang.voiceProfileName.c_str();
}

NVSP_FRONTEND_API const char* nvspFrontend_getPackWarnings(nvspFrontend_handle_t handle) {
  using namespace nvsp_frontend;
  Handle* h = asHandle(handle);
  if (!h) return "";

  std::lock_guard<std::mutex> lock(h->mu);
  return h->pack.loadWarnings.c_str();
}

NVSP_FRONTEND_API const char* nvspFrontend_getLastError(nvspFrontend_handle_t handle) {
  using namespace nvsp_frontend;
  Handle* h = asHandle(handle);
  if (!h) return "invalid handle";
  std::lock_guard<std::mutex> lock(h->mu);
  return h->lastError.c_str();
}

NVSP_FRONTEND_API int nvspFrontend_getABIVersion(void) {
  return NVSP_FRONTEND_ABI_VERSION;
}

NVSP_FRONTEND_API void nvspFrontend_setFrameExDefaults(
  nvspFrontend_handle_t handle,
  double creakiness,
  double breathiness,
  double jitter,
  double shimmer,
  double sharpness
) {
  using namespace nvsp_frontend;
  Handle* h = asHandle(handle);
  if (!h) return;

  std::lock_guard<std::mutex> lock(h->mu);
  h->frameExCreakiness = creakiness;
  h->frameExBreathiness = breathiness;
  h->frameExJitter = jitter;
  h->frameExShimmer = shimmer;
  h->frameExSharpness = sharpness;
}

NVSP_FRONTEND_API int nvspFrontend_getFrameExDefaults(
  nvspFrontend_handle_t handle,
  nvspFrontend_FrameEx* outDefaults
) {
  using namespace nvsp_frontend;
  Handle* h = asHandle(handle);
  if (!h || !outDefaults) return 0;

  std::lock_guard<std::mutex> lock(h->mu);
  outDefaults->creakiness = h->frameExCreakiness;
  outDefaults->breathiness = h->frameExBreathiness;
  outDefaults->jitter = h->frameExJitter;
  outDefaults->shimmer = h->frameExShimmer;
  outDefaults->sharpness = h->frameExSharpness;
  // Formant end targets: NAN means "no ramping" - per-phoneme only
  outDefaults->endCf1 = NAN;
  outDefaults->endCf2 = NAN;
  outDefaults->endCf3 = NAN;
  outDefaults->endPf1 = NAN;
  outDefaults->endPf2 = NAN;
  outDefaults->endPf3 = NAN;
  return 1;
}

// Shared implementation for queueIPA_Ex and queueIPA_ExWithText.
// textUtf8 may be NULL or "" to skip text parsing.
static int queueIPA_ExImpl(
  nvsp_frontend::Handle* h,
  const char* textUtf8,
  const char* ipaUtf8,
  double speed,
  double basePitch,
  double inflection,
  const char* clauseTypeUtf8,
  int userIndexBase,
  nvspFrontend_FrameExCallback cb,
  void* userData
) {
  using namespace nvsp_frontend;

  h->lastError.clear();

  if (!h->packLoaded) {
    PackSet pack;
    std::string err;
    if (!loadPackSet(h->packDir, "default", pack, err, h->overrideDir)) {
      setError(h, err.empty() ? "No language loaded and default load failed" : err);
      return 0;
    }
    h->pack = std::move(pack);
    h->packLoaded = true;
    h->langTag = "default";
  }

  if (!ipaUtf8) ipaUtf8 = "";

  // Unicode normalization: NFKC + strip invisible characters.
  // Prevents dictionary mismatches from NFD text (iOS/macOS copy-paste)
  // and invisible formatting chars from messaging apps (Telegram, WhatsApp).
  std::string normalizedText;
  if (textUtf8 && textUtf8[0]) {
    normalizedText = normalizeText(textUtf8);
    textUtf8 = normalizedText.c_str();
  }

  // Run text parser if text is available and there's work to do
  // (stress dict for stress correction, compound map for IPA merge,
  // or IPA overrides from the pronunciation dictionary).
  // Respect per-language dict type disabling.
  std::string parsedIpa;
  const char* finalIpa = ipaUtf8;
  {
    const auto& dis = h->disabledDictTypes.count(h->langTag)
        ? h->disabledDictTypes.at(h->langTag) : std::unordered_set<std::string>{};
    const bool stressOk = !h->pack.stressDict.empty() && dis.count("stress") == 0;
    const bool compoundOk = !h->pack.compoundMap.empty() && dis.count("compound") == 0;
    const bool hasIpaOverrides = !h->ipaOverrides.empty();
    static const std::unordered_map<std::string, std::vector<int>> emptyStress;
    static const std::unordered_map<std::string, std::vector<std::string>> emptyCompound;
    if (textUtf8 && textUtf8[0] && (stressOk || compoundOk || hasIpaOverrides)) {
      parsedIpa = runTextParser(textUtf8, ipaUtf8,
                                 stressOk ? h->pack.stressDict : emptyStress,
                                 compoundOk ? h->pack.compoundMap : emptyCompound,
                                 h->pack.lang.legalOnsets,
                                 h->pack.lang.numberExpansion,
                                 h->ipaOverrides);
      finalIpa = parsedIpa.c_str();
    }
  }

  char clauseType = '.';
  if (clauseTypeUtf8 && clauseTypeUtf8[0]) {
    clauseType = clauseTypeUtf8[0];
  }

  std::vector<Token> tokens;
  std::string err;
  // Reset per-utterance pass trace. Capacity was reserved at handle creation
  // so this clear() is O(1) and no allocation happens during the passes.
  h->passSnapshots.clear();
  if (!convertIpaToTokens(h->pack, finalIpa, speed, basePitch, inflection, clauseType,
                          tokens, err, &h->passSnapshots)) {
    setError(h, err.empty() ? "IPA conversion failed" : err);
    return 0;
  }

  // Determine whether this chunk starts/ends with a vowel-like phoneme.
  const Token* firstReal = nullptr;
  const Token* lastReal = nullptr;
  for (const Token& t : tokens) {
    if (!t.def || t.silence) continue;
    if (!firstReal) firstReal = &t;
    lastReal = &t;
  }

  auto isVowelLike = [](const Token& t) -> bool {
    if (!t.def) return false;
    const std::uint32_t f = t.def->flags;
    return (f & kIsVowel) || (f & kIsSemivowel);
  };

  auto isLiquidLike = [](const Token& t) -> bool {
    if (!t.def) return false;
    const std::uint32_t f = t.def->flags;
    return (f & kIsLiquid) || (f & kIsTap) || (f & kIsTrill);
  };

  const bool startsVowelLike = firstReal && isVowelLike(*firstReal);
  const bool startsLiquidLike = firstReal && isLiquidLike(*firstReal);
  const bool endsVowelLike = lastReal && isVowelLike(*lastReal);
  const bool hasRealPhoneme = (firstReal != nullptr);

  // Optional: insert a short silence between consecutive queueIPA calls.
  if (cb && h->streamHasSpeech && hasRealPhoneme) {
    const double gapMs = h->pack.lang.segmentBoundaryGapMs;
    const double fadeMs = h->pack.lang.segmentBoundaryFadeMs;
    if (gapMs > 0.0 || fadeMs > 0.0) {
      bool skip = false;
      if (h->pack.lang.segmentBoundarySkipVowelToVowel &&
          h->lastEndsVowelLike && startsVowelLike) {
        skip = true;
      }
      if (!skip && h->pack.lang.segmentBoundarySkipVowelToLiquid &&
          h->lastEndsVowelLike && startsLiquidLike) {
        skip = true;
      }
      if (!skip) {
        const double spd = (speed > 0.0) ? speed : 1.0;
        cb(userData, nullptr, nullptr, gapMs / spd, fadeMs / spd, userIndexBase);
      }
    }
  }

  // Build FrameEx defaults struct to pass to emitFramesEx.
  // Value-init so unlisted fields (fujisaki*, trans*, fricationTiltDb)
  // are 0.0 = neutral, never stack garbage.
  nvspFrontend_FrameEx frameExDefaults = {};
  frameExDefaults.creakiness = h->frameExCreakiness;
  frameExDefaults.breathiness = h->frameExBreathiness;
  frameExDefaults.jitter = h->frameExJitter;
  frameExDefaults.shimmer = h->frameExShimmer;
  frameExDefaults.sharpness = h->frameExSharpness;
  frameExDefaults.endCf1 = NAN;
  frameExDefaults.endCf2 = NAN;
  frameExDefaults.endCf3 = NAN;
  frameExDefaults.endPf1 = NAN;
  frameExDefaults.endPf2 = NAN;
  frameExDefaults.endPf3 = NAN;
  frameExDefaults.endVoiceAmplitude = NAN;  // hold flat unless a pass asks for a contour
  frameExDefaults.amplitudeOnsetMs = 0.0;   // no onset glide unless a pass asks for one
  frameExDefaults.cf7 = 6500.0;
  frameExDefaults.cb7 = 720.0;
  frameExDefaults.cf8 = 7500.0;
  frameExDefaults.cb8 = 1250.0;

  // Reset per-utterance frame trace. Capacity was reserved at handle creation
  // so this clear() is O(1) and emitFramesEx never allocates during synthesis.
  h->frameTrace.clear();
  emitFramesEx(h->pack, tokens, userIndexBase, speed, frameExDefaults,
               &h->trajectoryState, cb, userData, &h->frameTrace);

  if (hasRealPhoneme) {
    h->streamHasSpeech = true;
    h->lastEndsVowelLike = endsVowelLike;
  }
  return 1;
}

NVSP_FRONTEND_API int nvspFrontend_queueIPA_Ex(
  nvspFrontend_handle_t handle,
  const char* ipaUtf8,
  double speed,
  double basePitch,
  double inflection,
  const char* clauseTypeUtf8,
  int userIndexBase,
  nvspFrontend_FrameExCallback cb,
  void* userData
) {
  using namespace nvsp_frontend;
  Handle* h = asHandle(handle);
  if (!h) return 0;
  std::lock_guard<std::mutex> lock(h->mu);
  return queueIPA_ExImpl(h, "", ipaUtf8, speed, basePitch, inflection,
                         clauseTypeUtf8, userIndexBase, cb, userData);
}

NVSP_FRONTEND_API int nvspFrontend_queueIPA_ExWithText(
  nvspFrontend_handle_t handle,
  const char* textUtf8,
  const char* ipaUtf8,
  double speed,
  double basePitch,
  double inflection,
  const char* clauseTypeUtf8,
  int userIndexBase,
  nvspFrontend_FrameExCallback cb,
  void* userData
) {
  using namespace nvsp_frontend;
  Handle* h = asHandle(handle);
  if (!h) return 0;
  std::lock_guard<std::mutex> lock(h->mu);
  return queueIPA_ExImpl(h, textUtf8, ipaUtf8, speed, basePitch, inflection,
                         clauseTypeUtf8, userIndexBase, cb, userData);
}

NVSP_FRONTEND_API int nvspFrontend_getVoicingTone(
  nvspFrontend_handle_t handle,
  nvspFrontend_VoicingTone* outTone
) {
  using namespace nvsp_frontend;
  Handle* h = asHandle(handle);
  if (!h || !outTone) return 0;

  std::lock_guard<std::mutex> lock(h->mu);

  // Initialize with the defaults of SPEECHPLAYER_VOICINGTONE_DEFAULTS (but a
  // 5.5 dB high shelf where it has 4, and cascadeBwScale 1.0 where it has 0.9)
  // so that voice profiles only need to override fields they explicitly set.
  // Previously these were zeroed, which meant any profile with a partial
  // voicingTone: block would disable high-shelf EQ, pre-emphasis, etc.
  outTone->voicingPeakPos = 0.91;
  outTone->voicedPreEmphA = 0.92;
  outTone->voicedPreEmphMix = 0.35;
  outTone->highShelfGainDb = 5.5;
  outTone->highShelfFcHz = 2000.0;
  outTone->highShelfQ = 0.7;
  outTone->voicedTiltDbPerOct = 0.0;
  outTone->noiseGlottalModDepth = 0.0;
  outTone->pitchSyncF1DeltaHz = 0.0;
  outTone->pitchSyncB1DeltaHz = 0.0;
  outTone->speedQuotient = 2.0;
  outTone->aspirationTiltDbPerOct = 0.0;
  outTone->cascadeBwScale = 1.0;
  outTone->tremorDepth = 0.0;
  outTone->nasalBwScale = 1.0;
  outTone->f4FreqScale = 1.0;
  outTone->nasalGainScale = 1.0;
  // These two were left as the caller's memory held them (hosts copied only
  // the 17 fields before them, so nothing read them); the DSP's defaults.
  outTone->chorusDepth = 0.0;
  outTone->chorusDetuneHz = 2.0;

  // Check if we have a voice profile with voicing tone
  const std::string& profileName = h->pack.lang.voiceProfileName;
  if (profileName.empty()) return 0;

  if (!h->pack.voiceProfiles) return 0;
  const VoiceProfile* profile = h->pack.voiceProfiles->getProfile(profileName);
  if (!profile) return 0;
  if (!profile->hasVoicingTone) return 0;

  // Copy the voicing tone values
  const VoicingTone& vt = profile->voicingTone;
  if (vt.voicingPeakPos_set) outTone->voicingPeakPos = vt.voicingPeakPos;
  if (vt.voicedPreEmphA_set) outTone->voicedPreEmphA = vt.voicedPreEmphA;
  if (vt.voicedPreEmphMix_set) outTone->voicedPreEmphMix = vt.voicedPreEmphMix;
  if (vt.highShelfGainDb_set) outTone->highShelfGainDb = vt.highShelfGainDb;
  if (vt.highShelfFcHz_set) outTone->highShelfFcHz = vt.highShelfFcHz;
  if (vt.highShelfQ_set) outTone->highShelfQ = vt.highShelfQ;
  if (vt.voicedTiltDbPerOct_set) outTone->voicedTiltDbPerOct = vt.voicedTiltDbPerOct;
  if (vt.noiseGlottalModDepth_set) outTone->noiseGlottalModDepth = vt.noiseGlottalModDepth;
  if (vt.pitchSyncF1DeltaHz_set) outTone->pitchSyncF1DeltaHz = vt.pitchSyncF1DeltaHz;
  if (vt.pitchSyncB1DeltaHz_set) outTone->pitchSyncB1DeltaHz = vt.pitchSyncB1DeltaHz;
  if (vt.speedQuotient_set) outTone->speedQuotient = vt.speedQuotient;
  if (vt.aspirationTiltDbPerOct_set) outTone->aspirationTiltDbPerOct = vt.aspirationTiltDbPerOct;
  if (vt.cascadeBwScale_set) outTone->cascadeBwScale = vt.cascadeBwScale;
  if (vt.tremorDepth_set) outTone->tremorDepth = vt.tremorDepth;
  if (vt.nasalBwScale_set) outTone->nasalBwScale = vt.nasalBwScale;
  if (vt.f4FreqScale_set) outTone->f4FreqScale = vt.f4FreqScale;
  if (vt.nasalGainScale_set) outTone->nasalGainScale = vt.nasalGainScale;
  if (vt.chorusDepth_set) outTone->chorusDepth = vt.chorusDepth;
  if (vt.chorusDetuneHz_set) outTone->chorusDetuneHz = vt.chorusDetuneHz;

  return 1;  // Profile has explicit voicing tone
}

NVSP_FRONTEND_API const char* nvspFrontend_getVoiceProfileNames(nvspFrontend_handle_t handle) {
  using namespace nvsp_frontend;
  Handle* h = asHandle(handle);
  if (!h) return "";

  std::lock_guard<std::mutex> lock(h->mu);

  // Build newline-separated list of profile names
  h->profileNamesBuffer.clear();
  
  if (h->pack.voiceProfiles) {
    for (const auto& kv : h->pack.voiceProfiles->profiles) {
      h->profileNamesBuffer += kv.first;
      h->profileNamesBuffer += '\n';
    }
  }

  return h->profileNamesBuffer.c_str();
}

NVSP_FRONTEND_API int nvspFrontend_saveVoiceProfileSliders(
  nvspFrontend_handle_t handle,
  const char* profileNameUtf8,
  const nvspFrontend_VoiceProfileSliders* sliders
) {
  using namespace nvsp_frontend;
  Handle* h = asHandle(handle);
  if (!h || !profileNameUtf8 || !sliders) {
    if (h) setError(h, "Invalid parameters");
    return 0;
  }

  std::lock_guard<std::mutex> lock(h->mu);

  std::string profileName = profileNameUtf8;
  if (profileName.empty()) {
    setError(h, "Profile name cannot be empty");
    return 0;
  }

  // Build path to phonemes.yaml
  std::string phonemesPath = h->packDir + "/phonemes.yaml";
  
  // Read current file content
  std::ifstream inFile(nvsp_frontend::pathFromUtf8(phonemesPath));
  if (!inFile.is_open()) {
    setError(h, "Cannot open phonemes.yaml for reading");
    return 0;
  }
  
  std::vector<std::string> lines;
  std::string line;
  while (std::getline(inFile, line)) {
    // Remove trailing \r if present (Windows line endings)
    if (!line.empty() && line.back() == '\r') {
      line.pop_back();
    }
    lines.push_back(line);
  }
  inFile.close();

  // The 12 slider keys we write (7 VoicingTone + 5 FrameEx)
  // Order matters for nice YAML output
  struct SliderDef {
    const char* key;
    double value;
    int precision;
  };
  std::vector<SliderDef> sliderDefs = {
    {"voicedTiltDbPerOct", sliders->voicedTiltDbPerOct, 2},
    {"noiseGlottalModDepth", sliders->noiseGlottalModDepth, 2},
    {"pitchSyncF1DeltaHz", sliders->pitchSyncF1DeltaHz, 1},
    {"pitchSyncB1DeltaHz", sliders->pitchSyncB1DeltaHz, 1},
    {"speedQuotient", sliders->speedQuotient, 2},
    {"aspirationTiltDbPerOct", sliders->aspirationTiltDbPerOct, 2},
    {"cascadeBwScale", sliders->cascadeBwScale, 2},
    {"tremorDepth", sliders->tremorDepth, 2},
    {"creakiness", sliders->creakiness, 2},
    {"breathiness", sliders->breathiness, 2},
    {"jitter", sliders->jitter, 2},
    {"shimmer", sliders->shimmer, 2},
    {"sharpness", sliders->sharpness, 2},
  };

  // Track which slider keys we've written (to avoid duplicates)
  std::set<std::string> writtenKeys;

  // State machine for parsing
  bool inVoiceProfiles = false;
  bool inTargetProfile = false;
  bool inVoicingTone = false;
  bool foundProfile = false;
  bool foundVoicingTone = false;
  int voiceProfilesIndent = -1;
  int profileIndent = -1;
  int voicingToneIndent = -1;
  int voicingToneContentIndent = -1;

  std::vector<std::string> newLines;

  auto getIndent = [](const std::string& s) -> int {
    int indent = 0;
    for (char c : s) {
      if (c == ' ') indent++;
      else break;
    }
    return indent;
  };

  auto makeIndent = [](int n) -> std::string {
    return std::string(static_cast<size_t>(n), ' ');
  };

  // Helper to write all slider values
  auto writeAllSliders = [&](int indent) {
    for (const auto& sd : sliderDefs) {
      if (writtenKeys.find(sd.key) == writtenKeys.end()) {
        newLines.push_back(makeIndent(indent) + sd.key + ": " + formatDouble(sd.value, sd.precision));
        writtenKeys.insert(sd.key);
      }
    }
  };

  for (size_t i = 0; i < lines.size(); ++i) {
    const std::string& curLine = lines[i];
    bool skipLine = false;  // Set true to skip adding curLine to output
    
    std::string stripped = curLine;
    // Trim leading/trailing whitespace for comparison
    size_t start = stripped.find_first_not_of(" \t");
    if (start != std::string::npos) {
      stripped = stripped.substr(start);
    } else {
      stripped = "";
    }
    
    int indent = getIndent(curLine);

    // Check for voiceProfiles: at root level
    if (!curLine.empty() && curLine[0] != ' ' && curLine[0] != '\t') {
      if (stripped.find("voiceProfiles:") == 0) {
        inVoiceProfiles = true;
        voiceProfilesIndent = 0;
        profileIndent = -1;
        inTargetProfile = false;
        inVoicingTone = false;
      } else if (inVoiceProfiles) {
        // Left voiceProfiles section - if we were in target profile, close it
        if (inTargetProfile && !foundVoicingTone) {
          // Need to add voicingTone block before leaving
          int vtIndent = (profileIndent >= 0 ? profileIndent : 2) + 2;
          newLines.push_back(makeIndent(vtIndent) + "voicingTone:");
          writeAllSliders(vtIndent + 2);
          foundVoicingTone = true;
        } else if (inVoicingTone) {
          // Write any remaining slider values
          writeAllSliders(voicingToneContentIndent >= 0 ? voicingToneContentIndent : voicingToneIndent + 2);
          inVoicingTone = false;
        }
        inVoiceProfiles = false;
        inTargetProfile = false;
      }
    }

    if (inVoiceProfiles) {
      // Detect profile indent level
      if (profileIndent < 0 && !stripped.empty() && stripped.back() == ':' && indent > voiceProfilesIndent) {
        profileIndent = indent;
      }

      // Check if this is the target profile line
      if (indent == profileIndent && !stripped.empty()) {
        std::string potentialName = stripped;
        size_t colonPos = potentialName.find(':');
        if (colonPos != std::string::npos) {
          potentialName = potentialName.substr(0, colonPos);
        }
        
        if (potentialName == profileName) {
          inTargetProfile = true;
          foundProfile = true;
          inVoicingTone = false;
          foundVoicingTone = false;
          voicingToneIndent = -1;
          writtenKeys.clear();
        } else if (inTargetProfile) {
          // Moving to a different profile
          if (!foundVoicingTone) {
            // Add voicingTone block before the new profile
            int vtIndent = profileIndent + 2;
            newLines.push_back(makeIndent(vtIndent) + "voicingTone:");
            writeAllSliders(vtIndent + 2);
            foundVoicingTone = true;
          } else if (inVoicingTone) {
            // Write remaining sliders before leaving
            writeAllSliders(voicingToneContentIndent >= 0 ? voicingToneContentIndent : voicingToneIndent + 2);
          }
          inTargetProfile = false;
          inVoicingTone = false;
        }
      }

      // Inside target profile
      if (inTargetProfile && indent > profileIndent) {
        // Check for voicingTone:
        if (stripped.find("voicingTone:") == 0 && !inVoicingTone) {
          inVoicingTone = true;
          foundVoicingTone = true;
          voicingToneIndent = indent;
          voicingToneContentIndent = -1;
          newLines.push_back(curLine);
          continue;
        }

        // Check for sibling sections (classScales, phonemeOverrides)
        if ((stripped.find("classScales:") == 0 || stripped.find("phonemeOverrides:") == 0) 
            && indent == profileIndent + 2) {
          if (inVoicingTone) {
            // Write remaining sliders before sibling section
            writeAllSliders(voicingToneContentIndent >= 0 ? voicingToneContentIndent : voicingToneIndent + 2);
            inVoicingTone = false;
          } else if (!foundVoicingTone) {
            // Add voicingTone block before sibling
            int vtIndent = profileIndent + 2;
            newLines.push_back(makeIndent(vtIndent) + "voicingTone:");
            writeAllSliders(vtIndent + 2);
            foundVoicingTone = true;
          }
        }

        // Inside voicingTone block
        if (inVoicingTone && indent > voicingToneIndent) {
          if (voicingToneContentIndent < 0) {
            voicingToneContentIndent = indent;
          }

          // Check if this line is one of our slider keys
          size_t colonPos = stripped.find(':');
          if (colonPos != std::string::npos) {
            std::string key = stripped.substr(0, colonPos);
            
            // Check if it's one of our slider keys and replace if so
            for (const auto& sd : sliderDefs) {
              if (key == sd.key) {
                // Replace with new value (skip original line)
                if (writtenKeys.find(key) == writtenKeys.end()) {
                  newLines.push_back(makeIndent(indent) + sd.key + ": " + formatDouble(sd.value, sd.precision));
                  writtenKeys.insert(key);
                }
                skipLine = true;
                break;
              }
            }
            
            // Not a slider key - preserve it (hidden params like voicingPeakPos)
            // But first check if we've left voicingTone (indent decreased)
          }
        }
        
        // Check if we've left voicingTone block (indent back to profile level or voicingTone level)
        if (inVoicingTone && indent <= voicingToneIndent) {
          // Write remaining sliders
          writeAllSliders(voicingToneContentIndent >= 0 ? voicingToneContentIndent : voicingToneIndent + 2);
          inVoicingTone = false;
        }
      }
    }

    if (!skipLine) {
      newLines.push_back(curLine);
    }
  }

  // Handle end of file cases
  if (inVoicingTone) {
    writeAllSliders(voicingToneContentIndent >= 0 ? voicingToneContentIndent : voicingToneIndent + 2);
  } else if (inTargetProfile && !foundVoicingTone) {
    int vtIndent = (profileIndent >= 0 ? profileIndent : 2) + 2;
    newLines.push_back(makeIndent(vtIndent) + "voicingTone:");
    writeAllSliders(vtIndent + 2);
  }

  // If profile wasn't found at all, add it at the end of voiceProfiles section
  if (!foundProfile) {
    // Find where voiceProfiles section ends (or end of file)
    // For simplicity, append at end of file under voiceProfiles
    bool hasVoiceProfiles = false;
    for (const auto& l : lines) {
      if (l.find("voiceProfiles:") == 0) {
        hasVoiceProfiles = true;
        break;
      }
    }
    
    if (!hasVoiceProfiles) {
      // Add voiceProfiles section
      newLines.push_back("");
      newLines.push_back("voiceProfiles:");
    }
    
    // Add the new profile
    newLines.push_back("  " + profileName + ":");
    newLines.push_back("    voicingTone:");
    for (const auto& sd : sliderDefs) {
      newLines.push_back("      " + std::string(sd.key) + ": " + formatDouble(sd.value, sd.precision));
    }
  }

  // Write back to file
  std::ofstream outFile(nvsp_frontend::pathFromUtf8(phonemesPath));
  if (!outFile.is_open()) {
    setError(h, "Cannot open phonemes.yaml for writing");
    return 0;
  }

  for (size_t i = 0; i < newLines.size(); ++i) {
    outFile << newLines[i];
    if (i + 1 < newLines.size()) {
      outFile << '\n';
    }
  }
  outFile.close();

  return 1;
}

NVSP_FRONTEND_API int nvspFrontend_setPitchMode(
  nvspFrontend_handle_t handle,
  const char* modeUtf8
) {
  using namespace nvsp_frontend;
  Handle* h = asHandle(handle);
  if (!h || !modeUtf8) return 0;

  std::string mode = modeUtf8;
  if (mode != "espeak_style" && mode != "legacy" &&
      mode != "fujisaki_style" && mode != "impulse_style" &&
      mode != "klatt_style" && mode != "arato_style") {
    setError(h, "Unknown pitch mode: " + mode);
    return 0;
  }

  std::lock_guard<std::mutex> lock(h->mu);
  if (!h->packLoaded) {
    // Store for deferred apply — setLanguage will load the pack later.
    // Without this guard, accessing h->pack before a language is loaded
    // writes to uninitialized memory and crashes (Android #19 report).
    h->pendingPitchMode = mode;
    return 1;
  }
  h->pack.lang.legacyPitchMode = mode;
  return 1;
}

NVSP_FRONTEND_API void nvspFrontend_setLegacyPitchInflectionScale(
  nvspFrontend_handle_t handle,
  double scale
) {
  using namespace nvsp_frontend;
  Handle* h = asHandle(handle);
  if (!h) return;

  std::lock_guard<std::mutex> lock(h->mu);
  if (!h->packLoaded) {
    h->pendingInflectionScale = scale;
    h->hasPendingInflectionScale = true;
    return;
  }
  h->pack.lang.legacyPitchInflectionScale = scale;
}

NVSP_FRONTEND_API int nvspFrontend_nextClause(
  const char* textUtf8,
  int textLen,
  int pos,
  int pauseMode,
  int* clauseStart,
  int* clauseEnd,
  char* clauseType,
  double* pauseMs
) {
  if (!textUtf8 || textLen <= 0 || pos < 0 || pos >= textLen) return -1;
  nvsp_frontend::ClauseSpan span;
  if (!nvsp_frontend::nextClause(std::string_view(textUtf8, static_cast<size_t>(textLen)),
                                 static_cast<size_t>(pos), span))
    return -1;
  if (clauseStart) *clauseStart = static_cast<int>(span.start);
  if (clauseEnd) *clauseEnd = static_cast<int>(span.end);
  if (clauseType) *clauseType = span.type;
  if (pauseMs) *pauseMs = nvsp_frontend::clausePauseMs(span.pauseClass, pauseMode);
  return static_cast<int>(span.next);
}

NVSP_FRONTEND_API double nvspFrontend_scalePause(
  nvspFrontend_handle_t handle,
  double pauseMs,
  double rate,
  double queueStretch
) {
  using namespace nvsp_frontend;
  Handle* h = asHandle(handle);
  if (!h || !(pauseMs > 0.0)) return pauseMs;

  std::lock_guard<std::mutex> lock(h->mu);
  if (!h->packLoaded || !h->pack.lang.scalePauseToRate) return pauseMs;
  if (!(rate > 0.0) || !std::isfinite(rate)) return pauseMs;
  // A silence frame on a time-stretched player plays for its length divided
  // by the stretch (tests/test_pause_follows_rate.py measures it).  Queued
  // longer by as much, the pause heard is the scaled one.
  const double stretch = (queueStretch > 1.0 && std::isfinite(queueStretch)) ? queueStretch : 1.0;
  return pauseMs * clausePauseRateFactor(rate) * stretch;
}

NVSP_FRONTEND_API char* nvspFrontend_prepareText(
  nvspFrontend_handle_t handle,
  const char* textUtf8
) {
  return nvspFrontend_prepareClause(handle, textUtf8, 1);
}

NVSP_FRONTEND_API char* nvspFrontend_prepareClause(
  nvspFrontend_handle_t handle,
  const char* textUtf8,
  int isWholeText
) {
  using namespace nvsp_frontend;
  Handle* h = asHandle(handle);
  if (!h || !textUtf8 || !textUtf8[0]) return nullptr;

  std::lock_guard<std::mutex> lock(h->mu);
  if (!h->packLoaded) return nullptr;

  const std::string original(textUtf8);
  std::string input = normalizeText(original);

  // Single-character letter dict lookup: if the input is exactly one
  // Unicode codepoint and the language has a letter dict entry for it,
  // return the description (e.g. "y" → "i griega" in Spanish).
  // This must happen before eSpeak phonemization so all platforms
  // (Android, iOS, Speech Dispatcher) get correct character names.
  // Only when the letter is the whole text: as one clause of a longer text
  // it is a word ("Sim. É. Claro.", "Y, sin embargo, se fue.", #158).
  if (isWholeText && !h->pack.letterDict.empty()) {
    auto u32 = utf8ToU32(input);
    // A variation selector (U+FE0E text, U+FE0F emoji) is no character of
    // its own: keyboards put U+FE0F after an emoji, and the entry for "❤"
    // was skipped for "❤" + U+FE0F (#170).
    u32.erase(std::remove_if(u32.begin(), u32.end(),
                             [](char32_t c) { return c == 0xFE0E || c == 0xFE0F; }),
              u32.end());
    // A lone letter may arrive wrapped in punctuation or whitespace --
    // "r?", "¿r", "ó." -- when a line or a typed sequence is a single
    // letter next to a symbol (#122: Greg's "r" and "ó" next to
    // punctuation). Trim the edges to find the core codepoint; the
    // trimmed edges are kept around the spoken name so the punctuation
    // still shapes the prosody.
    std::size_t b = 0, e = u32.size();
    while (b < e && isPunctOrSpaceCodepoint(u32[b])) ++b;
    while (e > b && isPunctOrSpaceCodepoint(u32[e - 1])) --e;
    if (e > b) {
      // What is left is the key: one character, or a short string such as
      // a digraph ("ll", Hungarian "gy"), which the dictionary allows but
      // a one-codepoint lookup never found (#170).
      const std::u32string core = u32.substr(b, e - b);
      auto it = h->pack.letterDict.find(u32ToUtf8(core));
      if (it == h->pack.letterDict.end()) {
        // Case-fold retry (#122): dictionaries are authored in lowercase
        // ("á" -> "a acentuada"), but character navigation and typed-
        // character echo hand us capitals too. The NVDA driver already
        // folded on its side; every other platform reaches the dict only
        // through here, so "Á" / "R" silently missed on SAPI, Android,
        // iOS and Linux.
        std::u32string lower = core;
        for (char32_t& c : lower) c = foldCodepointLower(c);
        if (lower != core) {
          it = h->pack.letterDict.find(u32ToUtf8(lower));
        }
      }
      if (it != h->pack.letterDict.end()) {
        const std::string desc = u32ToUtf8(u32.substr(0, b)) + it->second
                               + u32ToUtf8(u32.substr(e));
        char* out = static_cast<char*>(std::malloc(desc.size() + 1));
        if (out) std::memcpy(out, desc.c_str(), desc.size() + 1);
        return out;
      }
    }
  }

  if (h->pack.lang.initialYBeforeConsonantAsI) {
    input = initialYBeforeConsonantAsI(input);
  }
  // Get disabled dict types for current language (empty set if none disabled).
  const auto& disabled = h->disabledDictTypes.count(h->langTag)
      ? h->disabledDictTypes.at(h->langTag) : std::unordered_set<std::string>{};
  // The rewrites leave the pronunciation dictionary's words to it (#231).
  const PronDict* pronDict = disabled.count("pronounce") ? nullptr : &h->pack.pronDict;

  if (h->pack.lang.twBeforeVowelAsTu) {
    input = twBeforeVowelAsTu(input, pronDict);
  }
  if (h->pack.lang.pronounceableCapsAsWords) {
    input = pronounceableCapsAsWords(input, pronDict);
  }
  h->ipaOverrides.clear();
  std::string result = prepareTextForEspeak(input, h->pack.compoundMap,
                                             h->pack.pronDict, disabled,
                                             h->langTag,
                                             h->pack.lang.yearSplittingEnabled,
                                             h->pack.lang.thousandsSeparatorCommaToSpace,
                                             h->pack.lang.numberExpansion.ohDigit,
                                             h->pack.lang.dictSuffixes,
                                             &h->ipaOverrides,
                                             h->pack.lang.twelveHourClockWords,
                                             h->pack.lang.decimalSeparator);

  if (result == original) return nullptr;  // no changes

  char* out = static_cast<char*>(std::malloc(result.size() + 1));
  if (!out) return nullptr;
  std::memcpy(out, result.c_str(), result.size() + 1);
  return out;
}

NVSP_FRONTEND_API void nvspFrontend_freeString(char* str) {
  std::free(str);
}

NVSP_FRONTEND_API char* nvspFrontend_exportData(
    nvspFrontend_handle_t handle,
    int domain,
    const char* langTagUtf8,
    const char* overridesJsonUtf8
) {
  using namespace nvsp_frontend;
  Handle* h = asHandle(handle);
  if (!h) return nullptr;

  std::lock_guard<std::mutex> lock(h->mu);

  // Parse overrides JSON into vector of (key, value) pairs.
  std::vector<std::pair<std::string, std::string>> overrides;
  if (overridesJsonUtf8 && overridesJsonUtf8[0]) {
    // Simple JSON object parser: {"key": "value", ...}
    std::string json(overridesJsonUtf8);
    // Find opening brace.
    auto brace = json.find('{');
    if (brace == std::string::npos) return nullptr;
    size_t pos = brace + 1;
    while (pos < json.size()) {
      // Skip whitespace.
      while (pos < json.size() && (json[pos] == ' ' || json[pos] == '\n' ||
             json[pos] == '\r' || json[pos] == '\t' || json[pos] == ',')) pos++;
      if (pos >= json.size() || json[pos] == '}') break;
      // Parse key (quoted string).
      if (json[pos] != '"') break;
      pos++;
      std::string key;
      while (pos < json.size() && json[pos] != '"') {
        if (json[pos] == '\\' && pos + 1 < json.size()) {
          pos++;
          switch (json[pos]) {
            case 'n': key += '\n'; break;
            case 't': key += '\t'; break;
            default: key += json[pos]; break;
          }
        } else {
          key += json[pos];
        }
        pos++;
      }
      if (pos < json.size()) pos++; // skip closing quote
      // Skip colon.
      while (pos < json.size() && (json[pos] == ' ' || json[pos] == ':')) pos++;
      // Parse value (quoted string).
      if (pos >= json.size() || json[pos] != '"') break;
      pos++;
      std::string val;
      while (pos < json.size() && json[pos] != '"') {
        if (json[pos] == '\\' && pos + 1 < json.size()) {
          pos++;
          switch (json[pos]) {
            case 'n': val += '\n'; break;
            case 't': val += '\t'; break;
            default: val += json[pos]; break;
          }
        } else {
          val += json[pos];
        }
        pos++;
      }
      if (pos < json.size()) pos++; // skip closing quote
      overrides.emplace_back(std::move(key), std::move(val));
    }
  }

  // Determine base file path.
  std::string basePath;
  bool isPhonemes = false;

  // Resolve packsRoot the same way pack.cpp does (check both direct and nested).
  auto findRoot = [](const std::string& dir) -> std::string {
    if (dir.empty()) return {};
    std::string direct = dir + "/phonemes.yaml";
    { std::ifstream t(nvsp_frontend::pathFromUtf8(direct)); if (t.good()) return dir; }
    std::string nested = dir + "/packs/phonemes.yaml";
    { std::ifstream t(nvsp_frontend::pathFromUtf8(nested)); if (t.good()) return dir + "/packs"; }
    return {};
  };

  if (domain == NVSP_DATA_PHONEMES) {
    isPhonemes = true;
    // Check override dir first, then pack dir.
    if (!h->overrideDir.empty()) {
      std::string ovRoot = findRoot(h->overrideDir);
      if (!ovRoot.empty()) basePath = ovRoot + "/phonemes.yaml";
    }
    if (basePath.empty()) {
      std::string root = findRoot(h->packDir);
      if (!root.empty()) basePath = root + "/phonemes.yaml";
    }
  } else if (domain == NVSP_DATA_SETTINGS) {
    std::string lang = langTagUtf8 ? std::string(langTagUtf8) : std::string();
    if (lang.empty()) return nullptr;

    // Check override dir first, then pack dir.
    if (!h->overrideDir.empty()) {
      std::string ovRoot = findRoot(h->overrideDir);
      if (!ovRoot.empty()) {
        std::string ovPath = ovRoot + "/lang/" + lang + ".yaml";
        std::ifstream test(nvsp_frontend::pathFromUtf8(ovPath));
        if (test.good()) basePath = ovPath;
      }
    }
    if (basePath.empty()) {
      std::string root = findRoot(h->packDir);
      if (!root.empty()) basePath = root + "/lang/" + lang + ".yaml";
    }
  } else {
    return nullptr;
  }

  // Verify file exists.
  {
    std::ifstream test(nvsp_frontend::pathFromUtf8(basePath));
    if (!test.good()) return nullptr;
  }

  // Call the surgical merge.
  std::string result = yaml_export::exportMergedYaml(basePath, overrides, isPhonemes);
  if (result.empty()) return nullptr;

  // Return malloc'd copy.
  char* out = static_cast<char*>(std::malloc(result.size() + 1));
  if (!out) return nullptr;
  std::memcpy(out, result.data(), result.size());
  out[result.size()] = '\0';
  return out;
}

NVSP_FRONTEND_API int nvspFrontend_applySettingOverrides(
  nvspFrontend_handle_t handle,
  const char* yamlSnippetUtf8
) {
  using namespace nvsp_frontend;
  Handle* h = asHandle(handle);
  if (!h || !yamlSnippetUtf8 || !yamlSnippetUtf8[0]) return 0;

  std::lock_guard<std::mutex> lock(h->mu);
  if (!h->packLoaded) return 0;

  bool ok = applySettingOverrides(h->pack.lang, std::string(yamlSnippetUtf8));
  if (ok) h->dataCache.invalidate();  // Old API changed settings — stale cache.
  return ok ? 1 : 0;
}

NVSP_FRONTEND_API char* nvspFrontend_getAvailableLanguages(nvspFrontend_handle_t handle) {
  using namespace nvsp_frontend;
  Handle* h = asHandle(handle);
  if (!h) return nullptr;

  std::lock_guard<std::mutex> lock(h->mu);

  auto langs = getAvailableLanguages(h->packDir);
  if (langs.empty()) return nullptr;

  std::string result;
  for (const auto& lang : langs) {
    result += lang;
    result += '\n';
  }

  char* out = static_cast<char*>(std::malloc(result.size() + 1));
  if (!out) return nullptr;
  std::memcpy(out, result.c_str(), result.size() + 1);
  return out;
}

// Data query API (getDataCount, queryData, setData, previewPhoneme) moved to
// frontend_data_api.cpp to reduce this file's size.

} // extern "C"
